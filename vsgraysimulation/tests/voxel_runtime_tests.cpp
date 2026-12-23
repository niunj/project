#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <vsgraysim/render/VoxelTaskScheduler.h>
#include "VoxelDeviceContext.h"
#include <vsgraysim/render/NativeFrameGraph.h>
#include "../lib/rendering/NativeVoxelSpatialIndex.h"
#include <vsgraysim/scene_runtime/NativeEarthDemand.h>
#include <cstdlib>
#include <algorithm>
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace vsgraysim::render;

static void check(bool ok,const char* message) {
    if(!ok)throw std::runtime_error(message);
}

static void jobs() {
    using Kind=VoxelTaskScheduler::Kind;
    std::atomic<int> completed=0;
    {
        VoxelTaskScheduler pool(1);
        auto nested=pool.submit(Kind::Terrain,[&]{return pool.submit(Kind::Voxel,[]{return 17;}).get();});
        check(nested.get()==17,"pool worker deadlocked on child");
        std::promise<void> started,release;
        auto stall=pool.submit(Kind::Terrain,[&]{started.set_value();release.get_future().wait();});
        started.get_future().wait();
        for(int i=0;i<256;++i)pool.trySubmit(Kind::Terrain,[]{});
        bool ranInline=false;
        auto refused=pool.trySubmit(Kind::Terrain,[&]{ranInline=true;});
        release.set_value();
        stall.get();
        check(!refused.valid()&&!ranInline,"streaming queue ran a decoder on the submitting thread");
        auto failure=pool.submit(Kind::Lighting,[]{throw std::runtime_error("expected");});
        bool caught=false;
        try {failure.get();}catch(const std::runtime_error&){caught=true;}
        check(caught,"lost task exception");
        pool.parallelFor(Kind::Voxel,1001,[&](size_t lo,size_t hi){completed+=int(hi-lo);});
        for(int i=0;i<300;++i)pool.submit(Kind::Upload,[&]{++completed;});
    }
    check(completed==1301,"scheduler failed to drain");
}

static void graphAndSpace() {
    using A=NativeGraphAccess;
    NativeFrameGraph graph;
    const auto id=graph.importBuffer({(VkBuffer)uintptr_t(1),128,0,0,false});
    const auto write=[&](uint64_t offset,uint64_t bytes) {
        return NativeGraphBufferUse{id,offset,bytes,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,A::Write};
    };
    const auto read=[&](uint64_t offset,uint64_t bytes) {
        return NativeGraphBufferUse{id,offset,bytes,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,A::Read};
    };
    graph.addPass({"dead initial",{}, {write(0,32)},{},{},true});
    graph.addPass({"dead reader",{}, {read(0,32)},{},{},true});
    const auto first=graph.addPass({"partial",{}, {write(0,64)},{},{},true});
    graph.addPass({"discard unused page",{}, {write(64,64)},{},{},true});
    const auto second=graph.addPass({"overwrite",{}, {write(0,32)},{},{},true});
    const auto explicitOnly=graph.addPass({"explicit",{},{},{},{},true});
    graph.addPass({"publish",{}, {read(0,64)},{explicitOnly},{}});
    const auto plan=graph.compile();
    check(plan.passes().size()==4&&plan.culledPasses()==3,"bad RAW liveness");
    check(plan.passes()[0].id.value==first.value&&plan.passes()[1].id.value==second.value&&
          plan.passes()[3].dependencies.size()==3,"partial versions or explicit dependencies lost");
    check(!plan.passes()[1].bufferBarriers.empty(),"WAW lost after pruning");

    NativeFrameGraph transfer;
    transfer.importBuffer({(VkBuffer)uintptr_t(1),128,0,0,true});
    transfer.addPass({"upload",{}, {write(0,32)},{},{},false,NativeGraphQueue::Transfer});
    auto vertex=read(32,32);
    vertex.stages=VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    vertex.access=VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    transfer.addPass({"render",{}, {read(0,32),vertex},{},{}});
    const auto batch=transfer.compile();
    check(batch.transfers().size()==1&&batch.passes().size()==1&&
          batch.transferWaitStages()==VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,"DMA wait includes unrelated geometry");
    transfer.addPass({"backwards",{}, {write(0,32)},{},{},false,NativeGraphQueue::Transfer});
    bool rejected=false;
    try {transfer.compile();}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"reverse transfer dependency would deadlock");
    NativeFrameGraph scratch;
    const auto color=scratch.importImage({(VkImage)uintptr_t(2),{VK_IMAGE_ASPECT_COLOR_BIT,0,2,0,1}});
    const auto store=[&](uint32_t mip) {
        return NativeGraphImageUse{color,{VK_IMAGE_ASPECT_COLOR_BIT,mip,1,0,1},VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,A::Write};
    };
    scratch.addPass({"resolve",{store(0)},{},{},{},true});
    scratch.addPass({"dead mip",{store(1)},{},{},{},true});
    scratch.addPass({"copy",{{color,{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_TRANSFER_READ_BIT,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,A::Read}},{},{},{}});
    scratch.addPass({"reuse",{store(0)},{},{},{}});
    const auto shared=scratch.compile();
    check(shared.culledPasses()==1&&shared.passes().size()==3,"dead mip retained");
    const auto& reuse=shared.passes().back();
    check(reuse.imageBarriers.size()==1&&reuse.imageBarriers[0].oldLayout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL&&
        (reuse.imageBarriers[0].srcAccessMask&VK_ACCESS_TRANSFER_READ_BIT),"reuse without WAR barrier");

    detail::NativeVoxelSpatialIndex index;
    const NativeMatrix identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    for(int frame=0;frame<3;++frame) {
        index.begin(33);
        for(int i=0;i<33;++i) {
            auto pose=identity;
            pose[12]=(frame==2&&i==23)?0.f:float(4*i);
            if(i==32)pose[3]=.05f;
            index.set(i,{{-.5f,-.5f,.1f},{.5f,.5f,.9f}},pose);
        }
        check(index.publish()==(frame==0?33u:frame==1?0u:1u),"spatial refit not local");
        const auto packets=index.gpuPackets();
        check(packets.size()==34&&packets[0].escape==1,"incomplete spatial packet or unsafe group cull");
        std::array<bool,33> seen{};
        for(const auto& leaf:packets.subspan(1)) {
            check(leaf.instance<seen.size()&&!seen[leaf.instance],"duplicate GPU spatial leaf");
            seen[leaf.instance]=true;
        }
        index.query(identity,1);
        auto shadow=identity;
        shadow[12]=-8.f;
        index.query(shadow,2);
        check(index.mask(0)==1&&index.mask(2)==2&&index.mask(32)==UINT32_MAX,"shadow or projective lost");
        check(index.mask(23)==(frame==2?1u:0u)&&index.rejected()==(frame==2?29u:30u),"stale spatial bounds");
    }
}

static void classifiedTiles(uint32_t width) {
    NativeVoxelRenderer renderer({width,288});
    auto view=nativePerspectiveView({0,0,0},{0,0,-1},1.1f,float(width)/288.f,.04f,20.f);
    view.layer=NativeVoxelLayer::BaseColor;
    NativeVoxelScene scene;
    // The join is aligned at 528, four pixels into a child at 536. Same cell
    // encoding: only the instance material flag distinguishes them.
    for(unsigned i=0;i<2;++i) {
        auto& solid=scene.solids.emplace_back();
        solid.object=i?"model":"terrain";
        solid.origin={i?0.f:-.8f,-.4f,-1.2f};
        solid.dimensions={8,8,8};
        solid.cellSize=.1f;
        solid.terrain=i==0;
        auto page=std::make_shared<NativeSolidPage>();
        page->cells.fill({i?0xff0000ffu:0xff00ff00u,127u<<16,0x01ff0090u,0.f,127u<<16});
        solid.pages={page};
    }
    const auto both=renderer.render(scene,view);
    if(both.hybridLighting&&!std::getenv("VSGRAYSIM_FRAGMENT_VOXEL_MATERIALS")&&
       std::getenv("VSGRAYSIM_REQUIRE_DEFERRED_VOXELS"))
        check(std::any_of(both.gpuPassTimings.begin(),both.gpuPassTimings.end(),
            [](const auto& t){return t.name=="resolve visible voxel materials";}),
            "missing visibility-driven compute resolve");
    check(both.visibleMaterialGroups>=both.solidTilesSubmitted&&both.visibleMaterialGroups<=both.surfaceTileCapacity&&
          !both.glassTilesSubmitted,"invalid compact material work list");
    const auto [terrain,model,mixed]=both.solidTileClasses;
    check(terrain&&model&&(width==536?mixed>0:mixed==0)&&terrain+model+mixed==both.solidTilesSubmitted&&
          both.solidTilesSubmitted<=both.surfaceTileCapacity,"missing or duplicated deferred tile class");
    check(both.rgba[4*(144*width+128)+1]>both.rgba[4*(144*width+128)]&&
          both.rgba[4*(144*width+400)]>both.rgba[4*(144*width+400)+1],"incorrect class colour");
    scene.solids.front().terrain=false;
    ++scene.revision;
    ++scene.contentRevision;
    const auto models=renderer.render(scene,view);
    check(models.solidTileClasses[1]&&models.solidTileClasses[0]==0&&models.solidTileClasses[2]==0,
          "stale terrain classification after a material change");
}

static void cachedModelTiles() {
    NativeVoxelRenderer renderer({1280,384});
    auto view=nativePerspectiveView({0,0,0},{0,0,-1},1.1f,1280.f/384.f,.04f,80.f);
    NativeVoxelScene scene;
    // A gap in the middle, two large visible models and a mix of glossy
    // and diffuse finishes. Keep enough distinct bricks for the full fit.
    for(unsigned side=0;side<2;++side) {
        auto& solid=scene.solids.emplace_back();
        solid.object=side?"east":"west";
        solid.origin={side?2.f:-8.4f,-1.6f,-12.f};
        solid.dimensions={64,32,32};
        solid.cellSize=.1f;
        for(unsigned brick=0;brick<128;++brick) {
            auto page=std::make_shared<NativeSolidPage>();
            const auto color=0xff604000u|(side<<7)|brick;
            page->cells.fill({color,127u<<16,brick%2?0x01ff0050u:0x01ff00c0u,0.f,127u<<16});
            solid.pages.push_back(std::move(page));
        }
    }
    const auto dry=renderer.render(scene,view);
    const auto centre=192*1280+640;
    check(dry.depth[centre]==0&&dry.depth[centre-164]>0&&dry.depth[centre+164]>0,
          "disjoint primary coverage lost a model or filled the gap");
    check(dry.solidTileClasses[1]>0&&dry.cachedModelTiles==dry.solidTileClasses[1]&&dry.materialFitBytes,
          "full-rate compute material cache not consumed by model tiles");
    auto lit=view;
    lit.pointLights={{{3,1,-7},{1,1,1},.12f,6.f},{{-3,1,-7},{2,2,2},.15f,6.f}};
    const auto fresh=renderer.render(scene,lit);
    lit.eye[0]+=.008f;
    lit.viewProjection=nativePerspectiveView(lit.eye,{0,0,-1},1.1f,1280.f/384.f,.04f,80.f).viewProjection;
    const auto pan=renderer.render(scene,lit);
    if(fresh.receiverHistoryBytes) {
        check(pan.receiverHistoryEligible&&!pan.pointVisibilityReused&&!pan.solidUploadBytes,
              "camera pan did not retain receiver history");
        lit.pointLights[0].position[0]+=.5f;
        check(!renderer.render(scene,lit).receiverHistoryEligible,"moved source retained stale receiver history");
    }
    scene.weather.surfaceWetness=.8f;
    ++scene.revision;
    const auto wet=renderer.render(scene,view);
    check(!wet.cachedModelTiles&&dry.depth==wet.depth&&dry.objectIds==wet.objectIds&&!wet.solidUploadBytes,
          "wet model retained dry specialization or changed geometry");
}

static void frames() {
    auto instance=VoxelDeviceContext::defaultInstance();
    const auto adapter=selectVulkanAdapter(instance->vk());
    auto device=VoxelDeviceContext::acquire(instance,adapter);
    check(device==VoxelDeviceContext::acquire(instance,adapter),"device not shared");
    const auto baseline=device->allocator.stats();
    {
        NativeVoxelRenderer primary({160,96}),other({160,96});
        auto view=nativePerspectiveView({0,0,0},{0,0,-1},1.1f,160.f/96.f,.04f,1600.f);
        NativeVoxelScene scene;
        auto page=std::make_shared<NativeGeometryPage>();
        page->vertices={{{-.4f,-1,-1},{0,0,1},{0,0}},{{.4f,-1,-1},{0,0,1},{1,0}},
            {{.4f,1,-1},{0,0,1},{1,1}},{{-.4f,1,-1},{0,0,1},{0,1}}};
        page->indices={0,1,2,0,2,3};
        page->sphere=nativePageSphere(*page);
        scene.geometry.push_back(page);
        scene.draws.emplace_back().object="wall";
        auto update=[&](unsigned i) {
            scene.tick=scene.revision=i;
            scene.timeSeconds=i/30.;
            scene.draws[0].pose[12]=.04f*i;
            if(i==3) {
                scene.textures={publishNativeTexturePage({1,1,{40,85,160,255}})};
                scene.draws[0].texture=0;
            }
        };
        std::vector<NativeVoxelFrame> reference;
        for(unsigned i=1;i<=6;++i) {
            update(i);
            reference.push_back(other.render(scene,view));
        }
        scene.textures.clear();
        scene.draws[0].texture=UINT32_MAX;
        for(unsigned i=1;i<=6;++i) {
            update(i);
            primary.enqueue(scene,view);
            if(i==2) {
                bool caught=false;
                try {primary.enqueue(scene,view);}catch(const std::logic_error&){caught=true;}
                check(caught,"queue overflow overwrote an in-flight frame");
            }
            if(i==1)continue;
            const auto result=primary.collect();
            const auto& expected=reference[i-2];
            check(result.serial==i-1&&result.tick==i-1,"stale frame metadata");
            check(result.framesInFlight==(i==2?1u:2u),"second frame did not overlap");
            check(result.depth==expected.depth&&result.motion==expected.motion&&
                result.objectIds==expected.objectIds&&result.rgba==expected.rgba,"in-flight attachment mismatch");
            const bool separate=device->transfer&&!std::getenv("VSGRAYSIM_NATIVE_SINGLE_QUEUE");
            check(result.transferQueueBytes==(separate?result.geometryUploadBytes+result.textureUploadBytes:0),
                "page copy on wrong queue");
            check(result.spatialLeaves==1&&result.spatialRefits==1,"missing scene index update");
            if(i==3)check(result.culledPasses>0,"resident frame did not prune upload");
            if(i>2)check(result.geometryUploadBytes==0,"pose/material update reuploaded geometry");
            check(result.gpuSuballocations>result.gpuMemoryBlocks&&result.gpuAllocatedBytes<=result.gpuReservedBytes,
                "allocator did not reuse blocks");
        }
        auto ready=primary.collectFor(250000);
        check((ready?std::move(*ready):primary.collect()).rgba==reference.back().rgba,"last frame mismatch");
        check(!primary.tryCollect()&&!primary.collectFor(1000),"empty FIFO returned stale pixels");
        // Prepare a successor while a completed frame is still owned by
        // the device. The callback and normal collect must deliver each
        // ticket exactly once, in order, including all auxiliary planes.
        {
            std::vector<NativeVoxelFrame> mailbox;
            const auto send=[&](NativeVoxelFrame&& f){mailbox.push_back(std::move(f));};
            primary.enqueue(scene,view,NativeVoxelReadback::MappedDisplay);
            const auto delivery=primary.displayCompletion();
            if(delivery.valid())delivery.wait();
            auto changed=scene;
            ++changed.tick;
            ++changed.revision;
            primary.enqueuePipelined(changed,view,NativeVoxelReadback::AllAttachments,send);
            if(delivery.valid())check(mailbox.size()==1,"completed image blocked by successor");
            while(mailbox.size()<2)mailbox.push_back(primary.collect());
            check(mailbox[0].tick==scene.tick&&mailbox[1].tick==changed.tick&&
                  mailbox[1].serial==mailbox[0].serial+1&&mailbox[1].depth==reference.back().depth&&
                  mailbox[1].objectIds==reference.back().objectIds&&!primary.tryCollect(),
                  "pipelined readback lost FIFO order or recycled an active slot");
        }
        // After more than the general 24-frame grace period the first
        // terrain image must still be physically resident, not just decoded.
        auto ground=scene;
        ground.draws[0].terrain=true;
        ground.textures={publishNativeTexturePage({1,1,{27,73,31,255}}),
                         publishNativeTexturePage({1,1,{84,82,73,255}})};
        const auto visit=[&](uint32_t index) {
            ground.draws[0].texture=index;
            ++ground.revision;
            ++ground.contentRevision;
            return other.render(ground,view);
        };
        const auto warmGround=visit(0);
        check(warmGround.textureUploadBytes>0,"terrain test did not upload an initial image");
        for(unsigned i=0;i<32;++i)visit(1);
        const auto revisit=visit(0);
        check(!revisit.textureUploadBytes&&revisit.rgba==warmGround.rgba,
              "returning view lost a physical terrain texture");
        // Edit one of many small pages while the previous slab is in use.
        // The second packet also covers the compute shader's partial group.
        auto many=scene;
        for(unsigned i=1;i<67;++i) {
            auto copy=std::make_shared<NativeGeometryPage>(*page);
            copy->vertices.front().uv[0]=float(i)*.001f;
            auto draw=many.draws.front();
            draw.geometry=uint32_t(many.geometry.size());
            draw.object="page"+std::to_string(i);
            draw.pose[12]=i==66?-.4f:float(i)*.0005f;
            many.geometry.push_back(copy);
            many.draws.push_back(draw);
        }
        primary.enqueue(many,view);
        auto editPage=std::make_shared<NativeGeometryPage>(*page);
        editPage->vertices.front().uv[0]=.55f;
        many.geometry.back()=editPage;
        ++many.contentRevision;
        primary.enqueue(many,view);
        const auto initial=primary.collect(),edited=primary.collect();
        const auto stable=primary.render(many,view);
        if(initial.gpuClusterCandidates)check(initial.spatialGpuVisible==67&&edited.spatialRefits==0&&
            stable.spatialGpuVisible==67&&stable.spatialUploadBytes==0,
            "GPU coverage or stable bounds were lost on a material edit");
        check(initial.uploadedGeometryPages==66&&edited.uploadedGeometryPages==1,
            "editing one geometry slice re-uploaded the slab");
        if(initial.gpuClusterCandidates) {
            const auto cachedView=primary.render(many,view);
            check(cachedView.gpuProjectionReuses&&cachedView.gpuCommandsReused&&cachedView.objectIds==stable.objectIds&&
                  cachedView.depth==stable.depth,"retired GPU command cache missed unchanged view");
            if(device->features.features.multiDrawIndirect)
                check(cachedView.gpuIndirectBatches<cachedView.gpuIndirectSlots,"distinct poses prevented GPU instance batching");
            if(device->indexing.drawIndirectCount&&cachedView.gpuIndirectBatches<cachedView.gpuIndirectSlots)
                check(cachedView.gpuCountedSlots>0,"GPU indirect count path did not consume a compatible run");
            auto movedInstance=many;
            movedInstance.draws.back().pose[12]+=.01f;
            auto partial=primary.render(movedInstance,view);
            check(!partial.gpuCommandsReused&&partial.clusterUploadBytes>0&&partial.clusterUploadBytes<initial.clusterUploadBytes&&
                  partial.spatialUploadBytes>0&&partial.spatialUploadBytes<initial.spatialUploadBytes&&
                  !partial.geometryUploadBytes,"one transform republished the entire GPU scene");
            auto batch=many;
            for(auto& draw:batch.draws)draw.pose=batch.draws.front().pose;
            auto batched=primary.render(batch,view);
            if(device->features.features.multiDrawIndirect) {
                check(batched.gpuIndirectBatches>0&&batched.gpuIndirectBatches<batched.gpuIndirectSlots,
                    "adjacent shared-slab draws were not merged");
                if(device->indexing.drawIndirectCount)
                    check(batched.gpuCountedSlots>=batched.gpuIndirectSlots-batched.gpuIndirectBatches,
                        "GPU count skipped a material range crossing the workgroup boundary");
                check(batched.objectIds==primary.render(batch,view).objectIds,
                    "indirect batch did not preserve object IDs");
            }
            // Same geometry, contiguous instance IDs, a visibility gap and
            // a tail beyond lane 63. Compare against distinct geometry ranges.
            auto strips=many;
            for(unsigned i=0;i<strips.draws.size();++i) {
                auto& draw=strips.draws[i];
                draw.pose[0]=.032f;
                draw.pose[12]=i==17?100.f:-.93f+.028f*i;
            }
            auto stripView=view;
            stripView.layer=NativeVoxelLayer::BaseColor;
            const auto separateStrips=primary.render(strips,stripView);
            for(auto& draw:strips.draws)draw.geometry=0;
            ++strips.contentRevision;
            const auto repeated=primary.render(strips,stripView);
            check(repeated.objectIds==separateStrips.objectIds&&repeated.depth==separateStrips.depth,
                "GPU instance compaction crossed an invisible lane or changed depth");
            // Cross two descriptor groups and a partial tail. Use visibly
            // distinct colours and disjoint strips to catch wrong array
            // indices, firstInstance, and reordering of GPU command slots.
            auto tiles=many;
            tiles.draws.resize(35);
            for(unsigned i=0;i<tiles.draws.size();++i) {
                auto& d=tiles.draws[i];
                d.terrain=true;
                d.pose[0]=.05f;
                d.pose[12]=-.85f+.05f*i;
                d.texture=uint32_t(tiles.textures.size());
                tiles.textures.push_back(publishNativeTexturePage({1,1,
                    {uint8_t(i*7),uint8_t(248-i*6),uint8_t(i%2?200:40),255}}));
            }
            auto tiledView=view;
            tiledView.layer=NativeVoxelLayer::BaseColor;
            const auto grouped=primary.render(tiles,tiledView);
            // All pixels are opaque. A nonzero coverage threshold forces
            // individual descriptors while retaining the terrain shading.
            for(auto& d:tiles.draws)d.surface[3]=.001f;
            const auto separate=primary.render(tiles,tiledView);
            check(grouped.objectIds==separate.objectIds,"Earth image array changed object IDs");
            check(grouped.depth==separate.depth,"Earth image array changed depth");
            check(grouped.rgba==separate.rgba,"Earth image array changed texture");
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(adapter.physical,&properties);
            const auto& limits=properties.limits;
            if(device->indexing.shaderSampledImageArrayNonUniformIndexing&&
               !std::getenv("VSGRAYSIM_SINGLE_EARTH_MATERIAL")&&
               limits.maxPerStageDescriptorSamplers>=70&&limits.maxPerStageDescriptorSampledImages>=70&&
               limits.maxDescriptorSetSamplers>=70&&limits.maxDescriptorSetSampledImages>=70&&
               limits.maxPerStageResources>=72&&limits.maxDrawIndirectCount>1)
                check(grouped.gpuIndirectBatches<separate.gpuIndirectBatches,
                      "independent Earth images did not batch");
            // Interleave repeat-sampled model pages with clamped terrain
            // pages, including duplicates across the 16-image boundary.
            for(size_t i=0;i<tiles.draws.size();++i) {
                auto& d=tiles.draws[i];
                d.terrain=i%3==0;
                d.texture=uint32_t(i%17);
                d.surface[3]=0.f;
            }
            auto mixed=primary.render(tiles,tiledView);
            for(unsigned i=0;i<4;++i)mixed=primary.render(tiles,tiledView);
            if(mixed.gpuMaterialTables)
                check(mixed.gpuTablesReused==mixed.gpuMaterialTables&&mixed.gpuMaterialImages<mixed.gpuMaterialInstances,
                      "GPU material table reuse or duplicate image elimination failed");
            for(auto& d:tiles.draws)d.surface[3]=.001f;
            auto individual=primary.render(tiles,tiledView);
            check(mixed.rgba==individual.rgba&&mixed.objectIds==individual.objectIds&&mixed.depth==individual.depth,
                  "mixed model and terrain bindings changed pixels");
            // Same albedo, independent normal, ORM and packed HDR emission.
            // The reference uses individually bound opaque coverage draws.
            for(unsigned i=0;i<tiles.draws.size();++i) {
                auto& d=tiles.draws[i];
                d.texture=0;
                d.terrain=false;
                d.surface[3]=0;
                d.normalTexture=uint32_t(tiles.textures.size());
                tiles.textures.push_back(publishNativeTexturePage({1,1,{uint8_t(64+i*3),128,249,255},
                    NativeTextureEncoding::Linear}));
                d.surfaceTexture=uint32_t(tiles.textures.size());
                tiles.textures.push_back(publishNativeTexturePage({1,1,{245,uint8_t(35+5*i),uint8_t(i*7),255},
                    NativeTextureEncoding::Linear}));
                d.emissiveTexture=uint32_t(tiles.textures.size());
                tiles.textures.push_back(publishNativeTexturePage({1,1,{uint8_t(i*7),1,7,137},NativeTextureEncoding::Rgb9e5}));
            }
            for(auto layer:{NativeVoxelLayer::SurfaceNormal,NativeVoxelLayer::RoughnessMetallic,NativeVoxelLayer::Emissive,
                            NativeVoxelLayer::Roughness,NativeVoxelLayer::Metalness,NativeVoxelLayer::Occlusion,
                            NativeVoxelLayer::CameraNormal,NativeVoxelLayer::CameraGeometricNormal}) {
                tiledView.layer=layer;
                auto pbr=primary.render(tiles,tiledView);
                auto reference=tiles;
                for(auto& d:reference.draws)d.surface[3]=.001f;
                auto separatePbr=primary.render(reference,tiledView);
                check(pbr.rgba==separatePbr.rgba&&pbr.depth==separatePbr.depth&&pbr.objectIds==separatePbr.objectIds,
                      "indexed PBR channel differs from single material");
                if(mixed.gpuMaterialTables)check(pbr.gpuMaterialTables>=2,"PBR materials bypassed GPU arrays");
            }
            auto layered=scene;
            layered.contentRevision=1;
            layered.geometry.push_back(page);
            layered.draws[0].lod[0]={1,.01f};
            auto policy=view;
            policy.geometricErrorPixels=2.f;
            policy.sunlight={0,0,0};
            layered.earthDemand=std::make_shared<NativeEarthDemand>();
            layered.earthDemand->parameters={{1.999f,.99f,.02f,30.f},{1,0,1000,2},{13,NativeEarthDemand::side,0,0}};
            const auto treeFrame=primary.render(layered,policy);
            check(treeFrame.gpuIndirectSlots==1,"shared LOD slab used per-tier indirect draws");
            check(treeFrame.earthNodesRebuilt>0,"resident tree not initialized");
            const auto requests=std::atomic_load(&layered.earthDemand->ready);
            check(bool(requests),"GPU did not publish Earth demand after the fence");
            uint32_t live=0;
            for(const auto& p:*requests)if(p[3]) {
                check(p[0]&&p[0]<=13&&p[1]<(2u<<p[0])&&p[2]<(1u<<p[0]),"invalid wrapped GPU tile address");
                ++live;
            }
            check(live>0,"empty GPU Earth request set");
            for(size_t j=1;j<requests->size();++j) {
                check((*requests)[j-1][3]>=(*requests)[j][3],"GPU request priority inversion");
                if((*requests)[j][3])check((*requests)[j-1]!=(*requests)[j],"duplicate GPU request");
            }
            auto blocked=std::make_shared<NativeEarthDemand>();
            blocked->parameters=layered.earthDemand->parameters;
            for(const auto& p:*requests)if(p[3])blocked->exclude(p[0],p[1],p[2]);
            layered.earthDemand=blocked;
            check(primary.render(layered,policy).gpuTierRequests==1,"retired GPU LOD feedback not consumed");
            auto filtered=std::atomic_load(&blocked->ready);
            check(bool(filtered),"missing second GPU demand batch");
            for(const auto& p:*filtered)if(p[3])check(std::find(requests->begin(),requests->end(),p)==requests->end(),
                "already resident Earth tile requested again");
            // A full bounded working set must not fall through to the next
            // nonresident ring on every frame, even with spare request slots.
            auto capped=std::make_shared<NativeEarthDemand>();
            capped->parameters=blocked->parameters;
            capped->parameters.budget[0]=13;
            layered.earthDemand=capped;
            const auto stableTree=primary.render(layered,policy);
            check(!stableTree.earthNodesRebuilt,"stationary frame rebuilt geodetic bounds");
            const auto firstRing=std::atomic_load(&capped->ready);
            check(firstRing&&(*firstRing)[0][3]&&!(*firstRing)[13][3],"GPU prefetch exceeded the source budget");
            auto full=std::make_shared<NativeEarthDemand>();
            full->parameters=capped->parameters;
            for(const auto& p:*firstRing)if(p[3])full->exclude(p[0],p[1],p[2]);
            layered.earthDemand=full;
            primary.render(layered,policy);
            const auto exhausted=std::atomic_load(&full->ready);
            check(exhausted&&!(*exhausted)[0][3],"full working set caused speculative LRU churn");
            const auto hot=std::atomic_load(&full->feedback);
            for(const auto& p:*firstRing)if(p[3])
                check(hot&&full->marked(hot->retained,p[0],p[1],p[2]),"resident page lost its GPU retention bit");
            auto orbit=std::make_shared<NativeEarthDemand>();
            orbit->parameters=capped->parameters;
            orbit->parameters.budget[3]=1;
            orbit->input.eye={0,0,40000000,9000};
            layered.earthDemand=orbit;
            primary.render(layered,policy);
            const auto distant=std::atomic_load(&orbit->ready);
            check(distant&&(*distant)[0][3]&&!(*distant)[7][3],"GPU ignored a terminal Earth ancestor");
            // A plane x >= 8,000 km rejects every Earth tile. Exercise
            // wrapped longitude, inactive layers and entries already resident.
            auto mask=std::make_shared<NativeEarthDemand>();
            mask->parameters=blocked->parameters;
            mask->parameters.budget[1]=1;
            mask->input.planes[0]={1,0,0,-8000000};
            mask->input.eye={0,0,40000000,9000};
            mask->exclude(1,0,1);
            layered.earthDemand=mask;
            primary.render(layered,policy);
            const auto visibility=std::atomic_load(&mask->feedback);
            check(visibility&&mask->culled(*visibility,1,0,1)&&mask->culled(*visibility,1,3,1)&&
                  mask->culled(*visibility,1,0,1,true)&&(mask->decision(*visibility,13,16375,8110)&NativeEarthDemand::Stop)&&
                  !mask->culled(*visibility,14,0,1)&&!mask->culled(*visibility,0,0,0),
                  "GPU visibility mask skipped resident, wrapped or inactive levels");
            auto near=std::make_shared<NativeEarthDemand>();
            near->parameters=mask->parameters;
            near->input.eye={6378140,0,0,9000};
            layered.earthDemand=near;
            primary.render(layered,policy);
            const auto split=std::atomic_load(&near->feedback);
            check(split&&(near->decision(*split,1,0,1)&12u)==NativeEarthDemand::Split,
                  "GPU did not request refinement of a coarse Earth tile");
            auto cert=std::make_shared<NativeEarthDemand>();
            cert->parameters={{1.f,.5f,1.f,30000.f},{1.f,0.f,1000.f,2.f},{12,16,0,0},{},{0,1,0,2}};
            cert->input.eye={6408137.f,0,0,12000};
            layered.earthDemand=cert;
            primary.render(layered,policy);
            const auto cut=std::atomic_load(&cert->feedback);
            check(cut&&(cert->decision(*cut,12,4096,2048)&3u)==NativeEarthDemand::Visible&&
                  !cert->culled(*cut,12,4096,2048),"GPU did not certify a visible nadir page");
            const auto siblings=cert->childrenOf(*cut,11,2048,1024);
            for(uint32_t k=0;k<4;++k) {
                const auto x=4096u+(k&1u),y=2048u+(k>>1u),code=(siblings>>(k*4))&15u;
                check(code==cert->decision(*cut,12,x,y)&&
                      (code&3u)==NativeEarthDemand::Visible,"GPU sibling expansion mismatch");
            }
            const auto branch=NativeEarthDemand::branch(*cut,11,2048,1024,siblings,false);
            check((branch&15u)==15u,"GPU hierarchy failed to reach the nadir leaves");
            check(!NativeEarthDemand::branch(*cut,11,2048,1024,(siblings&~3u)|1u,true),
                  "an unswept rejection survived camera motion");
            check(!NativeEarthDemand::branch(*cut,11,2048,1024,0,false),
                  "incomplete toroidal quartet was consumed");
            const auto replayEarth=[&](bool evict) {
                auto next=std::make_shared<NativeEarthDemand>();
                next->parameters=cert->parameters;
                next->input=cert->input;
                if(evict)next->exclude(12,4096,2048);
                layered.earthDemand=next;
                return primary.render(layered,policy);
            };
            // Prime both fenced queues, then change only the leaf mask.
            replayEarth(false);
            const auto idle=replayEarth(false);
            check(!idle.earthLevelsUpdated&&!idle.earthLevelsClassified&&
                  std::atomic_load(&layered.earthDemand->feedback)->branches==cut->branches,
                  "static Earth queue reran or lost the branch table");
            const auto masked=replayEarth(true);
            check(!masked.earthLevelsUpdated&&masked.earthLevelsClassified==1,
                  "a residency edit must rerank exactly one level");
            ++layered.contentRevision;
            check(!primary.render(layered,policy).gpuTierRequests,"stale GPU LOD after an edit");
            policy.viewProjection[12]+=.04f;
            const auto moved=primary.render(layered,policy);
            check(!moved.gpuTierRequests&&moved.gpuResidentLodDraws==1&&moved.clusterUploadBytes==0,
                "moving camera uploaded static GPU scene records or reused stale LOD");
            layered.contentRevision=0;
            primary.render(layered,policy);
            check(!primary.render(layered,policy).gpuTierRequests,"unversioned LOD consumed stale GPU feedback");
        }
        primary.enqueue(scene,view,NativeVoxelReadback::DisplayRgba8);
        primary.enqueue(scene,view,NativeVoxelReadback::ColorOnly);
        check(primary.collect().displayRgba.size()==160*96*4,"bad display frame");
        check(primary.collect().rgba.size()==160*96*4,"bad HDR frame");
        primary.enqueue(scene,view);
        primary.enqueue(scene,view);
        // Exercise off-screen primary pruning while an edited pool is
        // published. Re-entering the frustum must see the edit with no upload.
        NativeVoxelScene dynamic;
        auto& cube=dynamic.solids.emplace_back();
        cube.object="moving cube";
        cube.origin={-.4f,-.4f,-2.f};
        cube.dimensions={8,8,8};
        cube.cellSize=.1f;
        view.layer=NativeVoxelLayer::BaseColor;
        const auto edit=[&](uint32_t color) {
            auto page=std::make_shared<NativeSolidPage>();
            page->cells.fill({0xff000000u|color,127u<<16,0x01ff0090u,0.f,127u<<16});
            cube.pages={page};
            ++dynamic.contentRevision;
            ++dynamic.revision;
        };
        edit(0xff);
        const auto red=other.render(dynamic,view);
        const bool transfer=device->transfer&&!std::getenv("VSGRAYSIM_NATIVE_SINGLE_QUEUE");
        check(red.solidUploadBytes&&red.transferQueueBytes==
              (transfer?red.geometryUploadBytes+red.textureUploadBytes+red.solidUploadBytes:0),
              "initial solid page transfer failed");
        cube.pose[12]=200.f;
        other.enqueue(dynamic,view);
        edit(0xff00u);
        other.enqueue(dynamic,view);
        const auto hidden=other.collect();
        const auto updated=other.collect();
        check(hidden.culledPasses>=2&&updated.solidUploadBytes&&updated.transferQueueBytes==0,
              "offscreen edit bypassed ordered pool update");
        cube.pose[12]=0.f;
        const auto green=other.render(dynamic,view);
        const size_t centre=48*160+80;
        check(green.solidUploadBytes==0&&green.depth[centre]>0&&red.rgba[4*centre]>green.rgba[4*centre]&&
              green.rgba[4*centre+1]>red.rgba[4*centre+1],"off-screen solid edit lost");
        std::cout<<primary.deviceName()<<" peak pool "<<device->allocator.stats().peakReservedBytes<<" bytes\n";
    }
    const auto end=device->allocator.stats();
    check(end.liveBytes==baseline.liveBytes&&end.blocks==baseline.blocks&&end.allocations==baseline.allocations,
        "renderer close leaked memory");
}

int main(int argc,char** argv)try {
    if(argc==2&&std::string_view(argv[1])=="jobs")jobs();
    else if(argc==2&&std::string_view(argv[1])=="graph")graphAndSpace();
    else if(argc==2&&std::string_view(argv[1])=="tiles") {
        classifiedTiles(528);
        classifiedTiles(536);
        cachedModelTiles();
    }
    else frames();
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    if(std::string_view(e.what()).find("no Vulkan 1.2")!=std::string_view::npos)return 77;
    return 1;
}
