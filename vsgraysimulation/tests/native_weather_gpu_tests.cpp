#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <vsgraysim/render/NativeCloud.h>
#include <vsgraysim/render/PublishedCloudVolume.h>
#include <vsgraysim/render/NativeEnvironment.h>
#include <vsgraysim/render/NativeEarth.h>
#include <vsgraysim/weather/StormLightning.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string_view>

namespace {
using namespace vsgraysim::render;

void require(bool condition,const char* message) {
    if(!condition)throw std::runtime_error(message);
}

NativeVoxelScene occluder() {
    NativeVoxelScene scene;
    auto page=std::make_shared<NativeGeometryPage>();
    page->vertices={{{-.09f,-1.f,-.18f},{0,0,1},{0,0}},{{.09f,-1.f,-.18f},{0,0,1},{1,0}},
        {{.09f,1.f,-.18f},{0,0,1},{1,1}},{{-.09f,1.f,-.18f},{0,0,1},{0,1}}};
    page->indices={0,1,2,0,2,3};
    page->sphere=nativePageSphere(*page);
    scene.geometry.push_back(page);
    auto& draw=scene.draws.emplace_back();
    draw.object="precipitation-occluder";
    draw.tint={.3f,.4f,.5f,1.f};
    return scene;
}

size_t compareWeather(const NativeVoxelFrame& dry,const NativeVoxelFrame& wet,size_t minimumWeatherPixels=30) {
    require(dry.depth==wet.depth,"weather changed opaque depth");
    require(dry.objectIds==wet.objectIds,"weather changed object IDs");
    require(std::count_if(dry.depth.begin(),dry.depth.end(),[](float z){return z>0.f;})>100,
        "occluder did not reach the test viewport");
    size_t weatherPixels=0;
    for(size_t pixel=0;pixel<dry.depth.size();++pixel) {
        bool changed=false;
        for(size_t channel=0;channel<3;++channel) {
            const auto index=pixel*4+channel;
            require(std::isfinite(wet.rgba[index]),"non-finite weather radiance");
            changed=changed||std::abs(dry.rgba[index]-wet.rgba[index])>.001f;
        }
        if(!changed)continue;
        require(dry.depth[pixel]==0.f,"precipitation leaked through a near opaque surface");
        ++weatherPixels;
    }
    require(weatherPixels>minimumWeatherPixels,"precipitation did not reach the sky pixels");
    return weatherPixels;
}

void verifyDeepCloudShadow(NativeVoxelRenderer& renderer) {
    // Translate the receiver along a single solar ray in weather space.
    // Keep the camera, object and shading normal identical in chart space.
    auto scene=occluder();
    auto view=nativePerspectiveView({0,0,0},{0,0,-1},1.1f,1.6f,.04f,6000.f);
    view.layer=NativeVoxelLayer::Direct;
    view.sunDirection={0,.8f,.6f};
    view.sunlight={1,1,1};
    view.sunlightBeforeClouds=view.sunlight;
    auto capture=[&](float altitude) {
        auto field=std::make_shared<NativeCloudView>();
        field->origin={0,-altitude,-.75f*altitude};
        field->objects.push_back({{0,1500,-1125,.075f},{3000,600,3000,7200},{1,0,.37f,.73f},0,1});
        view.clouds=field;
        return renderer.render(scene,view);
    };
    const auto below=capture(0),inside=capture(1580),above=capture(3000);
    require(below.depth==inside.depth&&inside.depth==above.depth&&below.objectIds==above.objectIds,
            "deep cloud shadow changed geometry");
    auto mean=[](const NativeVoxelFrame& frame) {
        double total=0;
        size_t count=0;
        for(size_t i=0;i<frame.depth.size();++i)if(frame.depth[i]>0.f) {
            total+=frame.rgba[i*4];++count;
        }
        require(count>100,"deep-shadow receiver missing");
        return total/count;
    };
    const double low=mean(below),mid=mean(inside),high=mean(above);
    std::cout<<"deep shadow below="<<low<<" inside="<<mid<<" above="<<high<<std::endl;
    require(low+.001<mid&&mid+.001<high,"cloud path failed to shorten with receiver altitude");

    // A shallow passing cloud narrower than one regional texel should
    // occult the receiver. The neighbouring clear column must stay lit.
    auto smallCloud=[&](float x) {
        auto local=std::make_shared<NativeCloudView>();
        local->objects.push_back({{x,405,-303.75f,.35f},{64,38,55,154},{1,0,.27f,.31f},0,1});
        view.clouds=local;
        return renderer.render(scene,view);
    };
    const auto centre=smallCloud(0),edge=smallCloud(180),again=smallCloud(0);
    std::cout<<"local column centre="<<mean(centre)<<" clear="<<mean(edge)<<std::endl;
    require(mean(centre)<.85*mean(edge)&&mean(edge)>.96*high,
        "inner chart missed the sub-texel cloud or leaked into its neighbour");
    require(centre.depth==edge.depth&&centre.objectIds==edge.objectIds&&centre.rgba==again.rgba,
        "local shadow did not rewind or changed opaque geometry");

    // Unrelated radiance changes must not invalidate optical depth. A
    // discontinuity or rewind, however, must restore all four tile phases.
    view.sunlightBeforeClouds=NativeVec3{.8f,.8f,.8f};
    const auto relit=smallCloud(0);
    require(relit.cloudShadowReused&&relit.cloudShadowTilesUpdated==0,
            "radiance change invalidated optical depth");
    if(!std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_SHADOW")) {
        const auto tiles=centre.cloudShadowTilesUpdated;
        require(tiles>0,"missing initial deep shadow update");
        for(int i=1;i<=4;++i) {
            scene.timeSeconds+=1./30.;
            auto drift=smallCloud(.125f*i);
            require(!drift.cloudShadowReused&&4*drift.cloudShadowTilesUpdated==tiles,
                    "gradual motion failed to amortise shadow tiles");
        }
        auto paused=smallCloud(.5f);
        auto repeat=smallCloud(.5f);
        require(paused.cloudShadowReused&&paused.rgba==repeat.rgba,"paused cloud shadow drifted");
        scene.timeSeconds-=4./30.;
        auto rewound=smallCloud(0);
        require(rewound.cloudShadowTilesUpdated==tiles&&rewound.rgba==relit.rgba,
                "rewind left stale shadow tiles");
    }
}

void verifyCloudLightTiers(NativeVoxelRenderer& renderer) {
    auto field=std::make_shared<NativeCloudView>();
    field->objects.push_back({{0,0,11500,.075f},{2070,870,1400,4970},{1,0,.57f,.29f}});
    // The second receiver stays in the far tier throughout. It also
    // exercises two upstream ID bytes independent of the optical LOD bit.
    field->objects.push_back({{600,1300,18300,.094f},{1600,600,1250,3840},{1,0,.21f,.72f}});
    NativeVoxelScene scene;
    const auto capture=[&](float z) {
        auto view=nativePerspectiveView({0,0,z},{0,0,z-1},.75f,259.f/258.f,.1f,40000.f);
        view.clouds=field;
        view.sunDirection={0,.8f,.6f};
        renderer.resetHistory();
        return renderer.render(scene,view);
    };
    // resetHistory discards accumulation, but sampling parity still advances
    // with frame serial. Compare *both* phases against their own replay.
    const auto near=capture(-.5f),nearOdd=capture(-.5f);
    const auto far=capture(.5f),farOdd=capture(.5f),repeat=capture(.5f),repeatOdd=capture(.5f);
    const auto back=capture(-.5f),backOdd=capture(-.5f);
    require(near.cloudFieldObjects==2&&near.cloudCoarseLightObjects==1&&far.cloudCoarseLightObjects==2,
            "optical tier did not match the projected cloud bank");
    require(far.cloudFieldUpdates==1&&repeat.cloudFieldUpdates==0&&back.cloudFieldUpdates==1,
            "optical tier invalidated unrelated receivers or reused stale light");
    require(near.cloudTransportBytes==far.cloudTransportBytes,"optical tier changed the atlas allocation");
    require(near.depth==far.depth&&near.objectIds==far.objectIds,"optical tier changed opaque geometry");
    require(near.rgba==back.rgba&&nearOdd.rgba==backOdd.rgba,"near cloud field failed deterministic replay");
    require(far.rgba==repeat.rgba&&farOdd.rgba==repeatOdd.rgba,"far cloud field failed deterministic replay");
    double change=0.,energy=0.;
    for(size_t i=0;i<near.rgba.size();i+=4) {
        change+=std::abs(near.rgba[i]-far.rgba[i]);
        energy+=std::abs(near.rgba[i]);
    }
    std::cout<<"cloud light tier relative image change "<<change/std::max(energy,1.e-8)<<std::endl;
    require(energy>1.&&change<.04*energy,"optical LOD switch exceeds the image error budget");
}

void verifyCloudGuideEdges() {
    // The last guide cell has an unequal extent in x and y. The foreground
    // strip clips a bank of cumulus across the guide cells on both sides.
    constexpr auto timings="VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS";
    const bool setTimings=std::getenv(timings)==nullptr;
    if(setTimings)::setenv(timings,"1",1);
    NativeVoxelRenderer renderer({259,258});
    if(setTimings)::unsetenv(timings);
    auto view=nativePerspectiveView({0,0,0},{0,0,-1},1.1f,259.f/258.f,.04f,1600.f);
    auto scene=occluder();
    const auto clear=renderer.render(scene,view);
    auto clouds=std::make_shared<NativeCloudView>();
    clouds->objects.push_back({{45.f,0.f,160.f,.094f},{145.f,65.f,90.f,350.f},
        {1.f,0.f,.37f,.73f}});
    view.clouds=clouds;
    renderer.resetHistory();
    const auto guided=renderer.render(scene,view);
    std::cout<<"cloud guide temporal="<<guided.cloudTemporalResolved<<" slots="<<guided.cloudFieldObjects
             <<" updated="<<guided.cloudFieldUpdates<<" passes="<<guided.gpuPassTimings.size()<<'\n';
    if(!guided.cloudTemporalResolved||std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE"))return;
    ::setenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE","1",1);
    renderer.resetHistory();
    const auto full=renderer.render(scene,view);
    ::unsetenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE");
    require(full.depth==guided.depth&&full.motion==guided.motion&&full.objectIds==guided.objectIds,
        "spatial cloud reconstruction changed opaque depth, motion or ID");
    size_t sky=0,cloudPixels=0;
    double error=0.;
    for(size_t i=0;i<full.depth.size();++i) {
        float delta=0.f;
        for(size_t c=0;c<3;++c) {
            const auto j=4*i+c;
            const auto difference=std::abs(guided.rgba[j]-full.rgba[j]);
            require(std::isfinite(difference),"cloud reconstruction produced non-finite radiance");
            if(full.depth[i]>0.f)require(difference==0.f,"cloud light crossed a foreground edge");
            delta=std::max(delta,std::abs(full.rgba[j]-clear.rgba[j]));
            error+=difference;
        }
        sky+=full.depth[i]==0.f;
        cloudPixels+=full.depth[i]==0.f&&delta>.01f;
    }
    require(cloudPixels>200,"guide test did not cover a visible cloud bank");
    require(error/(3.*sky)<.004,"cloud guide no longer approximates the integrated radiance");
    // A weather morph can replace every object while the archive tick stays
    // fixed. The checkerboard can reconstruct the new sky from current rays
    // only. Reject motion from the old bank and keep the foreground intact.
    scene.timeSeconds+=1./6.;
    auto replacement=std::make_shared<NativeCloudView>(*clouds);
    replacement->objects.front().shape[2]=.92f;
    view.clouds=replacement;
    const auto current=renderer.render(scene,view);
    require(current.cloudCheckerboard&&!current.cloudHistoryReused,
        "spatial cloud sampling depended on stale weather history");
    // Replay both weather states for the reference: opaque surface lighting
    // has its own history, including shadows cast by the earlier cloud bank.
    renderer.resetHistory();
    ::setenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE","1",1);
    scene.timeSeconds-=1./6.;
    view.clouds=clouds;
    renderer.render(scene,view);
    scene.timeSeconds+=1./6.;
    view.clouds=replacement;
    const auto reference=renderer.render(scene,view);
    ::unsetenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE");
    require(current.depth==reference.depth&&current.objectIds==reference.objectIds,
        "new cloud changed foreground depth or identity");
    double transitionError=0.;
    for(size_t i=0;i<reference.depth.size();++i)for(size_t c=0;c<3;++c) {
        const auto difference=std::abs(current.rgba[4*i+c]-reference.rgba[4*i+c]);
        require(std::isfinite(difference),"new cloud object produced nonfinite radiance");
        if(reference.depth[i]>0.f)require(difference==0.f,"new cloud leaked through foreground");
        transitionError+=difference;
    }
    require(transitionError/(3.*sky)<.004,"weather morph lost current cloud radiance");
    view.clouds=clouds;
    renderer.resetHistory();
    renderer.render(scene,view);
    const auto integratedOptics=[](const NativeVoxelFrame& frame) {
        int optical=0,seeds=0,bounces=0,moments=0,banks=0;
        for(const auto& pass:frame.gpuPassTimings) {
            if(pass.name=="integrate object-space cloud light transport")++optical;
            if(pass.name=="seed cloud scattering") {
                require(optical==1&&bounces==0,"incident cloud light ran before optical paths");
                ++seeds;
            }
            if(pass.name=="propagate cloud scattering") {
                require(seeds==1,"cloud diffusion read uninitialized source");
                ++bounces;
            }
            if(pass.name=="resolve cloud radiance moment") {
                require(bounces==3,"radiance moment read unfinished scattering");
                ++moments;
            }
            if(pass.name=="filter bank radiance") {
                require(moments==1,"coarse radiance ran before the fine bank");
                ++banks;
            }
        }
        require(optical<=1&&seeds==optical&&bounces==3*seeds&&moments==seeds&&banks==seeds,
                "unexpected scatter orders or update on a clean field");
        return optical!=0;
    };
    if(guided.cloudFieldObjects&&!guided.gpuPassTimings.empty())
        require(integratedOptics(guided),"scattering missing on the first visible cloud");
    if(guided.cloudFieldObjects) {
        auto moved=nativePerspectiveView({.02f,0,0},{.02f,0,-1},1.1f,259.f/258.f,.04f,1600.f);
        moved.clouds=clouds;
        renderer.resetHistory();
        require(!integratedOptics(renderer.render(scene,moved)),"camera motion rebuilt identical cloud light paths");
        moved.sunDirection={.67f,.74f,0.f};
        renderer.resetHistory();
        const auto relit=renderer.render(scene,moved);
        require(relit.cloudFieldUpdates&&
                (relit.gpuPassTimings.empty()||integratedOptics(relit)),"changing the sun reused stale cloud light paths");
        verifyCloudLightTiers(renderer);
        {
            // Only the integrated travel changes. Object age and centres
            // stay fixed so a stale per-object cache cannot pass the test.
            NativeVoxelScene trace;
            auto weather=std::make_shared<NativeCloudView>();
            weather->regionalCover=.78f;
            weather->frontPhase=1.1f;
            weather->objects.push_back({{-275,20,2600,.074f},{1500,660,1270,3650},{1,0,.7f,.24f}});
            weather->objects.push_back({{420,120,2900,.058f},{1240,580,1070,3070},{1,0,.28f,.66f}});
            auto camera=nativePerspectiveView({0,0,0},{0,0,-1},.90f,259.f/258.f,.1f,21000.f);
            camera.clouds=weather;
            camera.skyParametersValid=true;
            camera.sunDirection={0,.8f,.6f};
            auto capture=[&](double travel) {
                camera.precipitationWindTravelXZ=std::array{travel,travel*.27};
                renderer.resetHistory();
                return renderer.render(trace,camera);
            };
            // Two parities per position, identical parity on replay.
            auto a=capture(0),paused=capture(0),b=capture(270),still=capture(270),back=capture(0);
            require(a.cloudFieldUpdates==2&&b.cloudFieldUpdates==2&&back.cloudFieldUpdates==2&&
                    !paused.cloudFieldUpdates&&!still.cloudFieldUpdates,"weather chart cache invalidation");
            require(a.rgba==back.rgba&&a.depth==b.depth&&a.objectIds==b.objectIds&&
                    a.cloudTransportBytes==b.cloudTransportBytes,"moving weather changed geometry or failed rewind");
            size_t changed=0;
            for(size_t i=0;i<a.rgba.size();i+=4) {
                require(std::isfinite(a.rgba[i])&&std::isfinite(b.rgba[i]),"non-finite bank illumination");
                changed+=std::abs(a.rgba[i]-b.rgba[i])>.001f;
            }
            std::cout<<"shared wind field changed "<<changed<<" pixels, rewind exact"<<std::endl;
            require(changed>500,"shared weather did not influence overlapping clouds");
        }
        // Fill the entire transport atlas, including the final mask row.
        // The 16 MiB noise bank and 64 optical slots must fit within 56 MiB.
        auto bank=std::make_shared<NativeCloudView>();
        for(int y=0;y<8;++y)for(int x=0;x<8;++x)
            bank->objects.push_back({{float(14*x-49),float(14*y-49),160.f,.12f},
                {5.f,4.f,6.f,15.f},{1.f,0.f,.37f,.73f}});
        view.clouds=bank;
        view.sunDirection={0,1,0};
        renderer.resetHistory();
        const auto packed=renderer.render(scene,view);
        require(packed.cloudVisibleObjects==64,"cloud bank left the test frustum");
        if(packed.pageBudgetBytes>=448ull*1024*1024)
            require(packed.cloudFieldObjects==64,"full cloud bank failed to fit the transport budget");
        require(packed.cloudTransportBytes==(16ull<<20)+655360ull*packed.cloudFieldObjects,
            "cloud occupancy allocated an additional optical slice");
        require(packed.depth==clear.depth&&packed.motion==clear.motion&&packed.objectIds==clear.objectIds,
            "packed cloud field changed opaque attachments");
        std::cout<<"packed cloud transport slots "<<packed.cloudFieldObjects<<"/64\n";
        if(packed.cloudFieldObjects==64) {
            require(packed.cloudFieldUpdates==64,"first use missed part of the atlas");
            view.sunlight={.4f,.3f,.28f};
            renderer.resetHistory();
            require(renderer.render(scene,view).cloudFieldUpdates==0,
                "changing only incident brightness recomputed optical depth");
            auto edited=std::make_shared<NativeCloudView>(*bank);
            edited->objects[7*8+3].shape[2]=.96f;
            view.clouds=edited;
            renderer.resetHistory();
            const auto partial=renderer.render(scene,view);
            require(partial.gpuPassTimings.empty()||integratedOptics(partial),"dirty cloud slots retained prior diffuse light");
            require(partial.cloudFieldUpdates>1&&partial.cloudFieldUpdates<64,
                "local cloud edit did not invalidate just the affected light paths");
            view.sunDirection={.6f,.8f,0};
            renderer.render(scene,view);
            view.sunDirection={0,1,0};
            renderer.resetHistory();
            const auto rebuilt=renderer.render(scene,view);
            require(rebuilt.cloudFieldUpdates==64&&partial.rgba==rebuilt.rgba,
                "incremental cloud update diverged from a full rebuild");
            std::cout<<"cloud field local update "<<partial.cloudFieldUpdates<<"/64, full rebuild identical\n";
            if(!std::getenv("VSGRAYSIM_NATIVE_CLOUD_RASTER")) {
                // The odd rightmost column changes parity. Run both phases
                // through the same guide, with and without indirect dispatch.
                for(int phase=0;phase<2;++phase) {
                    renderer.resetHistory();
                    const auto compact=renderer.render(scene,view);
                    require(compact.cloudRayQueueBytes&&compact.cloudRaysIntegrated>0&&
                        compact.cloudRaysIntegrated<=130u*258u,"invalid packed cloud ray count");
                    require(std::accumulate(compact.cloudRayReasons.begin(),compact.cloudRayReasons.end(),0u)
                        ==compact.cloudRaysIntegrated,"missing or duplicated ray classification");
                    ::setenv("VSGRAYSIM_NATIVE_CLOUD_RASTER","1",1);
                    renderer.render(scene,view);
                    renderer.resetHistory();
                    const auto raster=renderer.render(scene,view);
                    ::unsetenv("VSGRAYSIM_NATIVE_CLOUD_RASTER");
                    require(!raster.cloudRayQueueBytes&&compact.depth==raster.depth&&
                        compact.objectIds==raster.objectIds&&compact.motion==raster.motion,
                        "queue/raster opaque attachments differ");
                    for(size_t i=0;i<compact.rgba.size();++i)
                        require(std::abs(compact.rgba[i]-raster.rgba[i])<.002f,
                            "packed rays changed cloud color or missed a pixel");
                }
                // Alternating terrain heights under a cloud deck used to
                // spuriously demand exact rays at every ground discontinuity.
                NativeVoxelScene terrain;
                auto strips=std::make_shared<NativeGeometryPage>();
                for(int i=-75;i<75;++i) {
                    const float x=8.f*i,y=(i%2)?26.f:0.f;
                    const auto base=uint32_t(strips->vertices.size());
                    for(float z:{450.f,-650.f})for(float dx:{0.f,8.f})
                        strips->vertices.push_back({{x+dx,dx==0.f?y:26.f-y,z},{0,1,0},{0,0}});
                    strips->indices.insert(strips->indices.end(),{base,base+1,base+2,base+2,base+1,base+3});
                }
                strips->sphere=nativePageSphere(*strips);
                terrain.geometry.push_back(strips);
                terrain.draws.emplace_back().object="ground-under-deck";
                auto down=nativePerspectiveView({0,260,260},{0,0,0},.85f,259.f/258.f,.04f,1600.f);
                auto deck=std::make_shared<NativeCloudView>();
                deck->objects.push_back({{0,130,-130,.094f},{180,45,190,450},{1,0,.37f,.73f}});
                down.clouds=deck;
                renderer.resetHistory();
                const auto overhead=renderer.render(terrain,down);
                std::cout<<"overhead terrain samples "<<std::count_if(overhead.depth.begin(),overhead.depth.end(),
                    [](float z){return z>0.f;})<<", exact rays "<<overhead.cloudRaysIntegrated
                    <<", opaque rejections "<<overhead.cloudRayReasons[0]<<"\n";
                require(std::count_if(overhead.depth.begin(),overhead.depth.end(),
                    [](float z){return z>0.f;})>60000,"missing ground in cloud-floor test");
                require(overhead.cloudRayReasons[0]==0&&overhead.cloudRaysIntegrated<259*258/4,
                    "terrain under the deck forced redundant cloud integrals");
            }
        }
    }
    // The small silhouette case above never reaches the kilometre-scale
    // convection branch. Exercise it with an advected, partly stratified bank.
    auto towers=std::make_shared<NativeCloudView>();
    towers->wind={8,0,2};
    towers->objects.push_back({{0,-155,784,.12f},{1080,495,750,2592},
                               {1,0,.47f,.68f},20.f,.20f});
    auto crossing=nativePerspectiveView({0,0,0},{0,.09f,-1},1.1f,259.f/258.f,.04f,5000.f);
    crossing.clouds=towers;
    crossing.sunlight={1,.88f,.76f};
    crossing.sunDirection={.6f,.8f,0};
    renderer.resetHistory();
    const auto first=renderer.render(scene,crossing);
    auto drifting=std::make_shared<NativeCloudView>(*towers);
    drifting->objects[0].ageSeconds+=2.f;
    drifting->objects[0].centerAndDensity[0]+=16.f;
    drifting->objects[0].centerAndDensity[2]+=4.f;
    crossing.clouds=drifting;
    scene.timeSeconds+=2.;
    renderer.resetHistory();
    const auto next=renderer.render(scene,crossing);
    require(first.depth==next.depth&&first.objectIds==next.objectIds,
        "wind changed opaque visibility");
    size_t resolved=0;
    for(size_t i=0;i<first.depth.size();++i) {
        if(first.depth[i]>0)continue;
        float change=0;
        for(size_t c=0;c<3;++c) {
            const float a=first.rgba[i*4+c],b=next.rgba[i*4+c];
            require(std::isfinite(a)&&std::isfinite(b),"nonfinite cloud bank");
            change+=std::abs(a-b);
        }
        resolved+=change>.003f;
    }
    std::cout<<"moving cloud bank changed "<<resolved<<" sky pixels\n";
    require(resolved>500,"wind did not move the large cloud structure");
}

void verifyCloudScreenCoverage() {
    constexpr auto bypass="VSGRAYSIM_NATIVE_CLOUD_NO_TILE_CULL";
    if(std::getenv(bypass)||std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE"))return;
    constexpr uint32_t width=173,height=97;
    NativeVoxelRenderer renderer({width,height});
    NativeVoxelScene scene;
    auto field=std::make_shared<NativeCloudView>();
    // These off-axis cloud bodies have large published conservative reaches.
    // They occupy the first word in the normal projection-priority ordering.
    for(int i=0;i<32;++i) {
        const float x=160.f+2.f*float(i);
        field->objects.push_back({{x,0,90,.07f},{3,4,5,1500},
            {.6f,.8f,float(i)/32.f,.39f}});
    }
    const auto firstWord=std::make_shared<NativeCloudView>(*field);
    // Two visible receivers are in the second word. The first straddles
    // the eye plane; both have yawed, sheared bounds and resolved fringes.
    field->objects.push_back({{-9,2,6,.15f},{18,8,14,43.2f},{.6f,-.8f,.21f,.78f}});
    field->objects.push_back({{23,3,102,.11f},{49,17,32,118},{-.8f,.6f,.72f,.35f}});
    for(const auto& target:std::array{NativeVec3{0,0,-1},NativeVec3{.32f,.13f,-1},
                                      NativeVec3{-.45f,-.09f,-1}}) {
        auto view=nativePerspectiveView({0,0,0},target,1.05f,float(width)/height,.04f,1400.f);
        view.clouds=firstWord;
        renderer.resetHistory();
        const auto withoutReceivers=renderer.render(scene,view);
        view.clouds=field;
        renderer.resetHistory();
        const auto culled=renderer.render(scene,view);
        ::setenv(bypass,"1",1);
        renderer.resetHistory();
        const auto all=renderer.render(scene,view);
        ::unsetenv(bypass);
        require(culled.cloudVisibleObjects==34&&culled.rgba!=withoutReceivers.rgba,
            "second cloud mask word did not contribute to this camera");
        require(culled.rgba==all.rgba&&culled.depth==all.depth&&culled.motion==all.motion&&
            culled.objectIds==all.objectIds,"screen cloud candidates clipped a receiver or changed an opaque surface");
    }
}

void verifyMovingCloudFringe() {
    // Stay below the guide resolution to isolate the temporal pass. A
    // subpixel pan slides the thin fringe past an opaque foreground strip.
    NativeVoxelRenderer renderer({128,96});
    auto scene=occluder();
    auto first=nativePerspectiveView({0,0,0},{0,0,-1},1.1f,128.f/96.f,.04f,1600.f);
    auto moved=nativePerspectiveView({0,0,0},{.004f,0,-1},1.1f,128.f/96.f,.04f,1600.f);
    const auto clear=renderer.render(scene,moved);
    auto clouds=std::make_shared<NativeCloudView>();
    clouds->objects.push_back({{45,0,160,.094f},{145,65,90,350},{1,0,.37f,.73f}});
    clouds->wind={4.f,0,1.5f};
    first.clouds=moved.clouds=clouds;
    renderer.resetHistory();
    renderer.render(scene,first);
    scene.tick++;
    scene.timeSeconds=1./30.;
    const auto accumulated=renderer.render(scene,moved);
    if(!accumulated.cloudTemporalResolved)return;
    require(accumulated.cloudHistoryReused,"moving cloud fringe has no reusable history");
    if(!std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE"))
        require(accumulated.cloudCheckerboard,"subpixel motion did not exercise reconstructed cloud rays");
    renderer.resetHistory(); // full current integration at the identical pose and UTC
    const auto reference=renderer.render(scene,moved);
    size_t fringePixels=0;
    double error=0.;
    for(size_t pixel=0;pixel<reference.depth.size();++pixel) {
        if(reference.depth[pixel]>0.f)continue;
        float signal=0.f,deviation=0.f;
        for(size_t channel=0;channel<3;++channel) {
            const auto offset=4*pixel+channel;
            signal=std::max(signal,std::abs(reference.rgba[offset]-clear.rgba[offset]));
            const float difference=std::abs(accumulated.rgba[offset]-reference.rgba[offset]);
            require(std::isfinite(difference),"moving cloud fringe produced non-finite radiance");
            deviation=std::max(deviation,difference);
        }
        if(signal>.001f&&signal<.06f) {
            ++fringePixels;
            error+=deviation;
        }
    }
    require(fringePixels>60&&error/fringePixels<.0015,"moving thin cloud diverged from the full trace");
    // Exercise both measured and reconstructed histories over a longer
    // subpixel motion. Capture exact poses separately, preserving the
    // production temporal chain between successive frames.
    if(std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE"))return;
    constexpr int length=12;
    auto sequence=[&](bool exact,bool clearSky=false) {
        renderer.resetHistory();
        std::vector<NativeVoxelFrame> frames;
        for(int i=0;i<length;++i) {
            auto pose=nativePerspectiveView({0,0,0},{.004f*i,.001f*i,-1},1.1f,128.f/96.f,.04f,1600.f);
            auto wind=std::make_shared<NativeCloudView>(*clouds);
            auto& object=wind->objects.front();
            object.ageSeconds=float(i)/30.f;
            object.centerAndDensity[0]+=4.f*object.ageSeconds;
            object.centerAndDensity[2]+=1.5f*object.ageSeconds;
            if(!clearSky)pose.clouds=wind;
            scene.tick=i+1;
            scene.timeSeconds=object.ageSeconds;
            if(exact)renderer.resetHistory();
            frames.push_back(renderer.render(scene,pose));
        }
        return frames;
    };
    const auto tracked=sequence(false),truth=sequence(true),background=sequence(true,true);
    // Opaque TAA and reflections of the changing sky are legitimate on
    // the occluder. Match their history and illumination, changing only
    // the primary cloud sampling pattern in this control sequence.
    ::setenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE","1",1);
    const auto fullRate=sequence(false);
    ::unsetenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE");
    size_t count=0;
    double sum=0.,variation=0.;
    float foregroundError=0.f,opaqueHistory=0.f;
    for(int i=1;i<length;++i) {
        require(tracked[i].cloudHistoryReused&&tracked[i].cloudCheckerboard,
            "wind sequence did not reuse checkerboard history");
        require(!truth[i].cloudCheckerboard&&!truth[i].cloudHistoryReused&&!fullRate[i].cloudCheckerboard,
            "moving cloud reference used spatial reconstruction or stale history");
        require(tracked[i].depth==truth[i].depth&&tracked[i].objectIds==truth[i].objectIds,
            "temporal clouds changed geometry");
        for(size_t j=0;j<truth[i].depth.size();++j) {
            const auto base=4*j;
            const float signal=std::abs(truth[i].rgba[base]-background[i].rgba[base]);
            const bool foreground=truth[i].depth[j]>0.f;
            const bool fringe=!foreground&&signal>.001f&&signal<.06f&&truth[i-1].depth[j]<=0.f;
            if(fringe)++count;
            for(size_t channel=0;channel<3;++channel) {
                const auto k=base+channel;
                const float diff=tracked[i].rgba[k]-truth[i].rgba[k];
                require(std::isfinite(diff),"temporal cloud history is not finite");
                if(foreground) {
                    foregroundError=std::max(foregroundError,std::abs(tracked[i].rgba[k]-fullRate[i].rgba[k]));
                    opaqueHistory=std::max(opaqueHistory,std::abs(fullRate[i].rgba[k]-truth[i].rgba[k]));
                } else if(fringe) {
                    sum+=std::abs(diff);
                    variation+=std::abs(diff-(tracked[i-1].rgba[k]-truth[i-1].rgba[k]));
                }
            }
        }
    }
    const auto components=3*std::max<size_t>(1,count);
    std::cout<<"moving fringe samples="<<count<<" RGB MAE="<<sum/components
             <<" residual delta="<<variation/components<<std::endl;
    std::cout<<"foreground cloud delta="<<foregroundError<<" opaque TAA="<<opaqueHistory<<std::endl;
    require(foregroundError<1.e-6,"old cloud survived foreground disocclusion");
    require(count>500&&sum/components<.002&&variation/components<.003,"persistent fringe error during wind and pan");
}

NativeVoxelFrame captureCloudScattering(NativeVoxelRenderer& renderer,float verticalFov,float sunOffsetDegrees,
                                        float density,bool ice) {
    auto view=nativePerspectiveView({0,0,0},{0,1,-1},verticalFov,1.6f,.04f,5000.f);
    const auto offset=sunOffsetDegrees*.01745329252f;
    view.sunDirection={-std::sin(offset),.70710678f*std::cos(offset),-.70710678f*std::cos(offset)};
    // A neutral source against black isolates single scattering in linear HDR.
    view.sunlight=view.skyLight={0,0,0};
    view.sunlightBeforeClouds=NativeVec3{1,1,1};
    auto field=std::make_shared<NativeCloudView>();
    field->origin[1]=ice?-6000.f:0.f;
    field->objects.push_back({{0,400.f-field->origin[1],400.f,density},{1300,75,1300,3100},
                              {1,0,.37f,.73f},0.f,ice?0.f:1.f});
    view.clouds=field;
    renderer.resetHistory();
    return renderer.render(NativeVoxelScene{},view);
}

void verifyWaterCloudCorona(NativeVoxelRenderer& renderer) {
    constexpr float verticalFov=.32f;
    const auto dry=captureCloudScattering(renderer,verticalFov,0.f,0.f,false);
    const auto liquid=captureCloudScattering(renderer,verticalFov,0.f,.035f,false);
    const auto developed=captureCloudScattering(renderer,verticalFov,0.f,.14f,false);
    const auto ice=captureCloudScattering(renderer,verticalFov,0.f,.10f,true);
    const auto opaque=captureCloudScattering(renderer,verticalFov,0.f,4.f,false);
    auto redMinusBlue=[](const NativeVoxelFrame& frame,float angleDegrees) {
        const int centre=int(frame.extent.width/2);
        const int offset=int(std::round(.5*frame.extent.height*std::tan(angleDegrees*.01745329252)/
                                        std::tan(.5*verticalFov)));
        double red=0.,blue=0.;
        for(int sign:{-1,1})for(int dy=-1;dy<=1;++dy) {
            const size_t pixel=size_t(int(frame.extent.height/2)+dy)*frame.extent.width+
                               centre+sign*offset;
            red+=frame.rgba[4*pixel]; blue+=frame.rgba[4*pixel+2];
        }
        return (red-blue)/std::max(1.e-8,red+blue);
    };
    require(redMinusBlue(liquid,.55f)<-.04&&redMinusBlue(liquid,2.3f)>.05,
        "thin liquid cloud lacks its blue inner aureole or red diffraction margin");
    // Same shape, pixel footprint and zero rain. A higher liquid content
    // grows the droplets and moves the red margin toward the light.
    require(redMinusBlue(developed,1.2f)>.07&&redMinusBlue(liquid,1.2f)<-.02&&
            redMinusBlue(developed,2.0f)<.04&&redMinusBlue(liquid,2.0f)>.07,
        "two dry-weather cloud objects produced the same angular corona");
    require(std::abs(redMinusBlue(dry,2.3f))<.01&&std::abs(redMinusBlue(ice,2.3f))<.01,
        "the liquid-drop corona leaked into clear or ice-only sky");
    const auto green=4*((ice.extent.height/2)*ice.extent.width+ice.extent.width/2)+1;
    require(ice.rgba[green]>.01f&&opaque.rgba[green]>0.f&&opaque.rgba[green]<.15f*liquid.rgba[green]&&
            std::abs(redMinusBlue(opaque,2.3f))<.01,
        "ice control is empty or the single-scatter water corona remains in an optically thick cloud");
}

void verifyIceCloudHalo(NativeVoxelRenderer& renderer) {
    constexpr float verticalFov=.16f,radiansPerDegree=.01745329252f;
    // The halo falls across the central row with the source just outside
    // the view. Moving the source must move its dispersed rim across the
    // same ice cloud without changing the angular distance to that rim.
    const auto sample=[&](const NativeVoxelFrame& frame,float offset,float scatteringAngle) {
        const float focalPixels=.5f*frame.extent.height/std::tan(.5f*verticalFov);
        const int x=int(std::lround(.5f*frame.extent.width-.5f+
                                   focalPixels*std::tan((scatteringAngle-offset)*radiansPerDegree)));
        NativeVec3 rgb{};
        const int mid=int(frame.extent.height/2);
        for(int y=mid-6;y<mid+6;++y) {
            const size_t pixel=size_t(y)*frame.extent.width+x;
            for(size_t c=0;c<3;++c)rgb[c]+=frame.rgba[4*pixel+c]/12.f;
        }
        return rgb;
    };
    for(float offset:{22.f,24.f}) {
        const auto ice=captureCloudScattering(renderer,verticalFov,offset,.10f,true);
        NativeVec3 peak{},angle{};
        for(int row=0;row<=120;++row) {
            const float separation=19.f+float(row)*.05f;
            const auto rgb=sample(ice,offset,separation);
            for(size_t c=0;c<3;++c)if(rgb[c]>peak[c]) {
                peak[c]=rgb[c];angle[c]=separation;
            }
        }
        const float inside=sample(ice,offset,20.8f)[1],outside=sample(ice,offset,24.f)[1];
        require(peak[1]>1.6f*std::max(inside,outside)&&inside>.01f&&
                angle[0]>21.5f&&angle[0]<22.f&&angle[1]>21.9f&&angle[1]<22.35f&&
                angle[2]>22.2f&&angle[2]<22.8f&&angle[0]<angle[1]&&angle[1]<angle[2],
            "ice-prism halo lost its 22 degree bright rim or its red-to-blue dispersion");
    }
    const auto water=captureCloudScattering(renderer,verticalFov,22.f,.10f,false);
    const auto empty=captureCloudScattering(renderer,verticalFov,22.f,0.f,false);
    const auto centre=sample(water,22.f,22.f);
    require(centre[1]>.01f&&std::abs(centre[1]-sample(water,22.f,20.8f)[1])<.07f*centre[1]&&
            std::abs(centre[0]-centre[2])<.015f*centre[1]&&sample(empty,22.f,22.f)[1]<1.e-6f,
        "a 22 degree ice halo appeared in liquid cloud or empty sky");
}

void verifyLocalMedium(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={-42.42,173.7,0,0};
    scene.weather.visibilityM=1350;
    scene.weather.humidity=.96f;
    scene.weather.fogHeightM=125;
    scene.weather.windSpeedMps=9;
    auto input=nativeEnvironmentInput(scene);
    input.drawClouds=false;
    auto view=nativePerspectiveView({0,24,0},{0,26,-60},.62f,1.6f,.05f,8000.f);
    applyNativeEnvironment(view,evaluateNativeEnvironment(input));
    const auto capture=[&](){
        renderer.resetHistory();
        return renderer.render(scene,view);
    };
    const auto fog=capture();
    require(fog.rgba==capture().rgba,"paused fog changed without input");
    const auto advance=[&](double t) {
        scene.timeSeconds=input.timeSeconds=t;
        applyNativeEnvironment(view,evaluateNativeEnvironment(input));
        return renderer.render(scene,view);
    };
    ++scene.contentRevision; // presentation page switch, unchanged weather
    const auto continuous=advance(.04);
    require(continuous.fogHistoryReused&&continuous.depth==fog.depth&&continuous.objectIds==fog.objectIds,
        "continuous medium did not accept history or changed geometry");
    renderer.selectView(9123);
    require(!advance(.06).fogHistoryReused,"new view inherited foreign air history");
    renderer.selectView(0);
    require(advance(.08).fogHistoryReused,"switching view lost the original medium history");
    renderer.releaseView(9123);
    require(!advance(0.).fogHistoryReused,"time reversal reused future air history");
    require(!advance(.7).fogHistoryReused,"large temporal cut reused air history");
    advance(0.);
    view.pointLights.push_back({{0,25,-40},{1300,400,125},2.f,65.f});
    const auto lit=capture();
    require(fog.objectIds==lit.objectIds&&fog.depth==lit.depth,"light shafts changed geometry buffers");
    double gain=0;
    for(size_t i=0;i<lit.rgba.size();i+=4) {
        require(std::isfinite(lit.rgba[i]),"nonfinite volume radiance");
        gain+=lit.rgba[i]-fog.rgba[i];
    }
    require(gain>1.,"point light did not illuminate the volume");
    view.pointLights.clear();
    scene.timeSeconds=input.timeSeconds=27.;
    applyNativeEnvironment(view,evaluateNativeEnvironment(input));
    require(capture().rgba!=fog.rgba,"volume did not advect with the wind");
    scene.timeSeconds=input.timeSeconds=0.;
    applyNativeEnvironment(view,evaluateNativeEnvironment(input));
    require(capture().rgba==fog.rgba,"volume did not rewind with the simulation");

    // Move an off-camera cloud across the solar beam, without changing
    // the sun, the observer, the fog density or the horizon background.
    view.sunDirection={0,.8f,.6f};
    view.sunlight={1,1,1};
    view.sunlightBeforeClouds=view.sunlight;
    auto shafts=[&](float east) {
        auto field=std::make_shared<NativeCloudView>();
        field->objects.push_back({{east,2000,-900,.24f},{530,230,1650,4000},{1,0,.31f,.46f},0,1});
        view.clouds=field;
        return capture();
    };
    const auto west=shafts(-440),east=shafts(440);
    require(west.depth==east.depth&&west.objectIds==east.objectIds,"shaft occlusion changed geometry");
    double left=0,right=0;
    for(size_t i=0;i<west.depth.size();++i) {
        const auto change=east.rgba[4*i]-west.rgba[4*i];
        if(i%west.extent.width<west.extent.width/3)left+=change;
        if(i%west.extent.width>2*west.extent.width/3)right+=change;
    }
    std::cout<<"off-camera cloud shifted shaft light "<<left<<" / "<<right<<std::endl;
    require(left>1.&&right< -1.,"volume missed the moving off-camera solar occluder");
}

void verifyHydrometeorLayerCutoff(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={25.0747,121.5422,0,0};
    scene.weather.rainMmHour=14.f;
    scene.weather.visibilityM=5000.f;
    scene.weather.cloudBaseM=180.f;
    scene.weather.cloudTopM=2200.f;
    auto input=nativeEnvironmentInput(scene);
    input.drawClouds=false;
    const auto environment=evaluateNativeEnvironment(input);
    const auto layer=nativePrecipitationOptics(environment.fogExtinction,scene.weather.rainMmHour,0.f,
        scene.weather.cloudBaseM,scene.weather.cloudTopM);
    const float aboveLayer=layer[3]+150.f;
    require(layer[3]>layer[2]&&aboveLayer<scene.weather.cloudTopM,
        "precipitation witness is missing the gap between liquid precipitation and cloud top");
    const auto compareTimes=[&](float height) {
        auto view=nativePerspectiveView({0,height,0},{0,height+20.f,-60.f},.44f,1.6f,.04f,140.f);
        applyNativeEnvironment(view,environment);
        renderer.resetHistory();
        scene.timeSeconds=0.;
        const auto first=renderer.render(scene,view);
        renderer.resetHistory();
        scene.timeSeconds=.093;
        const auto next=renderer.render(scene,view);
        require(first.depth==next.depth&&first.objectIds==next.objectIds,
            "rain layer changed depth or object IDs at a static camera");
        return first.rgba!=next.rgba;
    };
    require(compareTimes(90.f),"rain did not advect below its optical layer");
    require(!compareTimes(aboveLayer),"visible drops persisted above the hydrometeor layer");
}

void verifyOvercastSky(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={25.0747,121.5422,0,0};
    scene.weather.utcHours=4.;
    scene.weather.cloudBaseM=120.f;
    scene.weather.cloudTopM=640.f;
    scene.weather.cloudCover=scene.weather.overcast=1.f;
    scene.weather.visibilityM=80000.f;
    auto input=nativeEnvironmentInput(scene);
    input.drawClouds=false; // isolate the unresolved boundary without a nearby cloud
    const auto environment=evaluateNativeEnvironment(input);
    const auto sample=[&](float cosine) {
        auto view=nativePerspectiveView({0,2,0},{0,2+cosine,-std::sqrt(1.f-cosine*cosine)},
            .12f,1.6f,.04f,10000.f);
        applyNativeEnvironment(view,environment);
        renderer.resetHistory();
        const auto frame=renderer.render(scene,view);
        return frame.rgba[(100*320+160)*4+1];
    };
    // A short foreground path in clean air approximates the angular
    // boundary directly. Its predicted upper/lower radiance ratio is 1.73.
    const auto lower=sample(.25f),upper=sample(.80f);
    require(lower>0.f&&upper>1.5f*lower&&upper<1.9f*lower,
        "low overcast sky and upper sky lost their shared angular radiance profile");
}

void verifyKaikouraSunset(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={-42.41410529561751,173.69580595561078,0.,0.};
    scene.weather.utcDate={2026,12,8};
    scene.weather.cloudCover=scene.weather.overcast=0.f;
    scene.weather.visibilityM=48000.f;
    auto probe=[&](double utc,bool opposite) {
        scene.weather.utcHours=utc;
        auto input=nativeEnvironmentInput(scene);
        input.observerHeightM=680.f;
        input.drawClouds=false;
        const auto state=evaluateNativeEnvironment(input);
        const float factor=opposite?-1000.f:1000.f;
        // Keep the same elevation after the geometric sun has set. Read
        // linear HDR before any display exposure or highlight compression.
        auto view=nativePerspectiveView({0,680,0},{factor*state.sunDirection[0],719.f,
            factor*state.sunDirection[2]},.15f,1.6f,.1f,200000.f);
        applyNativeEnvironment(view,state);
        renderer.resetHistory();
        const auto frame=renderer.render(scene,view);
        float peak=0.f,background=0.f;
        for(int y=65;y<108;++y)for(int x=65;x<255;++x) {
            const auto idx=4*(y*320+x);
            for(int c=0;c<3;++c)
                require(std::isfinite(frame.rgba[idx+c])&&frame.rgba[idx+c]>=0.f,
                    "non-finite twilight radiance");
            if(std::abs(x-160)<14)peak=std::max(peak,frame.rgba[idx]);
            if(x<85)background+=frame.rgba[idx]/(43.f*20.f);
        }
        return std::array{peak,background};
    };
    const auto west=probe(7.55,false),east=probe(7.55,true),after=probe(8.14,false);
    std::cout<<"Kaikoura sunset linear red: disc "<<west[0]<<" sky "<<west[1]
             <<" opposite "<<east[1]<<" twilight "<<after[1]<<std::endl;
    require(west[0]>1.25f*west[1]&&west[1]>east[1]&&east[1]>0.f,
            "low sun lost its disc or directional forward scattering");
    require(after[1]>0.f&&after[0]<west[0]&&after[1]<west[1],
            "sunset failed to fade to a finite twilight");
}

void verifyNightSkyRadiance(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={25.078,121.772,0.,0.};
    scene.weather.utcDate={2026,9,26};
    scene.weather.utcHours=16.;
    scene.weather.cloudBaseM=850.f;
    scene.weather.cloudTopM=2700.f;
    scene.weather.cloudCover=.92f;
    auto input=nativeEnvironmentInput(scene);
    input.drawClouds=false; // measure the sky behind a resolved cloud ray
    input.observerHeightM=3600.f;
    const auto state=evaluateNativeEnvironment(input);
    require(state.sunElevationDegrees<-18.f&&state.moonElevationDegrees>15.f,
        "night-sky witness needs a full dark sky with the Moon above the observer");
    auto continuum=[&](float elevation) {
        auto view=nativePerspectiveView({0,3600,0},{0,3600+1000.f*std::sin(elevation),-1000.f*std::cos(elevation)},
            .12f,1.6f,.1f,20000.f);
        applyNativeEnvironment(view,state);
        renderer.resetHistory();
        const auto frame=renderer.render(scene,view);
        // Each window can contain catalog stars. Compare robust channel
        // medians of the diffuse sky in the linear HDR attachment.
        NativeVec3 median{};
        for(size_t c=0;c<3;++c) {
            std::array<float,121> samples{};
            for(size_t i=0;i<samples.size();++i)
                samples[i]=frame.rgba[4*((95+i/11)*320+155+i%11)+c];
            auto middle=samples.begin()+samples.size()/2;
            std::nth_element(samples.begin(),middle,samples.end());
            median[c]=*middle;
        }
        return median;
    };
    const auto horizon=continuum(.045f),upper=continuum(.48f);
    const float incident=state.moonlight[1]/state.lunarCloudTransmission;
    require(upper[1]>.02f*incident&&upper[1]<4.f*incident&&
            horizon[0]<6.f*incident&&horizon[1]>0.f,
        "night airglow, stars or galactic emission escaped the shared linear sky-light budget");
}

void verifyLunarDiscFlux(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={25.078,121.772,0.,0.};
    scene.weather.utcDate={2026,9,26};
    scene.weather.utcHours=16.;
    scene.weather.cloudCover=scene.weather.overcast=0.f;
    scene.weather.visibilityM=100000.f;
    auto input=nativeEnvironmentInput(scene);
    input.drawClouds=false;
    input.observerHeightM=3600.f;
    const auto state=evaluateNativeEnvironment(input);
    const auto& moon=state.moonDirection;
    const NativeVec3 eye{0,3600.f,0},aim{1000*moon[0],eye[1]+1000*moon[1],1000*moon[2]};
    const auto flux=[&](float fov) {
        auto view=nativePerspectiveView(eye,aim,fov,1.6f,.1f,20000.f);
        applyNativeEnvironment(view,state);
        renderer.resetHistory();
        const auto frame=renderer.render(scene,view);
        const double pixel=2.*std::tan(.5*fov)/200.;
        const double radius=state.moonAngularRadius/pixel;
        double inner=0.,background=0.;
        int innerPixels=0,outerPixels=0;
        // The empty annulus measures the local sky in the same exposure.
        for(int y=0;y<200;++y)for(int x=0;x<320;++x) {
            const double r=std::hypot(x-159.5,y-99.5);
            const float value=frame.rgba[4*(320*y+x)+1];
            if(r<radius+2.) {inner+=value;++innerPixels;}
            else if(r>radius+3.&&r<radius+7.) {background+=value;++outerPixels;}
        }
        return (inner-background*innerPixels/outerPixels)*pixel*pixel;
    };
    const double close=flux(.07f),wide=flux(.35f);
    require(close>.35*state.moonlight[1]&&close<1.6*state.moonlight[1],
        "HDR lunar disc no longer agrees with the full-moon light illuminating the scene");
    require(std::abs(wide-close)<.13*close,"changing field of view changed integrated lunar flux");
}

void verifyCelestialDeckTransmission(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={25.078,121.772,0.,0.};
    scene.weather.utcDate={2026,9,26};
    scene.weather.utcHours=16.;
    scene.weather.visibilityM=80000.f;
    scene.weather.cloudBaseM=900.f;
    const auto discSignal=[&](float eyeHeight,float top,bool covered) {
        scene.weather.cloudTopM=top;
        scene.weather.overcast=scene.weather.cloudCover=covered?1.f:0.f;
        auto input=nativeEnvironmentInput(scene);
        input.observerHeightM=eyeHeight;
        input.drawClouds=false; // isolate the regional deck from individual cloud objects
        const auto state=evaluateNativeEnvironment(input);
        const auto& moon=state.moonDirection;
        NativeVec3 eye{0.f,eyeHeight,0.f},aim{1000*moon[0],eyeHeight+1000*moon[1],1000*moon[2]};
        auto view=nativePerspectiveView(eye,aim,.07f,1.6f,.1f,20000.f);
        applyNativeEnvironment(view,state);
        renderer.resetHistory();
        const auto frame=renderer.render(scene,view);
        float centre=0.f,sky=0.f;
        for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx) {
            const size_t p=size_t(100+dy)*320+160+dx;
            centre+=frame.rgba[p*4+1];
            sky+=.5f*(frame.rgba[(p-32)*4+1]+frame.rgba[(p+32)*4+1]);
        }
        require(centre>0.f&&sky>0.f,"a closed nocturnal deck must still emit diffuse light");
        return (centre-sky)/25.f;
    };
    const float clear=discSignal(200.f,2400.f,false);
    const float thin=discSignal(200.f,955.f,true);
    const float thick=discSignal(200.f,2400.f,true);
    const float above=discSignal(2600.f,2400.f,true);
    const float clearAbove=discSignal(2600.f,2400.f,false);
    require(clear>0.f&&thin>.15f*clear&&thin<.85f*clear&&std::abs(thick)<.001f*clear,
        "thin and thick night clouds do not attenuate the actual lunar disc by path length");
    require(std::abs(above-clearAbove)<.01f*clearAbove,
        "a deck below the observer still obscures the Moon above it");
}

void verifyWallFilm(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    auto wall=std::make_shared<NativeGeometryPage>();
    wall->vertices={{{-4,-3,0},{0,0,1},{0,0}},{{4,-3,0},{0,0,1},{1,0}},
                    {{4,3,0},{0,0,1},{1,1}},{{-4,3,0},{0,0,1},{0,1}}};
    wall->indices={0,1,2,0,2,3};
    wall->sphere=nativePageSphere(*wall);
    scene.geometry.push_back(wall);
    auto& draw=scene.draws.emplace_back();
    draw.object="porous-wall";
    draw.tint={.45f,.47f,.5f,1.f};
    auto view=nativePerspectiveView({0,0,5},{0,0,0},.8f,1.6f,.05f,80.f);
    view.layer=NativeVoxelLayer::BaseColor;
    const auto sample=[&](float film,float snow) {
        scene.weather.surfaceWetness=film;
        scene.weather.snowCover=snow;
        renderer.resetHistory();
        return renderer.render(scene,view);
    };
    const auto dry=sample(0,0),snow=sample(0,.96f),wet=sample(.91f,0);
    require(dry.rgba==snow.rgba,"vertical wall accumulated horizontal snow cover");
    require(wet.depth==dry.depth&&wet.objectIds==dry.objectIds,"runoff modified wall geometry");
    size_t count=0;
    double loss=0.;
    for(size_t i=0;i<dry.depth.size();++i)if(dry.depth[i]>0.f) {
        loss+=dry.rgba[i*4]-wet.rgba[i*4];
        ++count;
    }
    require(count>500&&loss>.002*count&&loss<.16*count,"wall runoff absent or over-darkened");

    // Same low-detail shell with two atlas regions. Only the dark blue
    // texels should have a low-roughness lobe. A painted wall stays opaque.
    draw.tint={1.f,1.f,1.f,1.f};
    draw.object="building-survey-wall";
    scene.textures.push_back(publishNativeTexturePage({2,1,{10,20,31,255,164,153,146,255},
                                                        NativeTextureEncoding::Linear}));
    draw.texture=0;
    view.layer=NativeVoxelLayer::Roughness;
    const auto shell=sample(0,0);
    require(shell.depth==dry.depth&&shell.objectIds==dry.objectIds,
        "facade relief modified geometric depth or instance index");
    const auto mid=shell.depth.size()/2;
    const auto width=shell.extent.width;
    require(shell.rgba[4*(mid+width/6)]+.12f<shell.rgba[4*(mid+5*width/6)],
        "survey glazing was not separated from the cladding");
    draw.surfaceTexture=0;
    const auto authored=sample(0,0);
    draw.object="ordinary-model";
    const auto control=sample(0,0);
    require(authored.rgba==control.rgba,"inferred shell material overrode an authored surface map");

    // Regional shells also ship a generated ORM map and an occupied
    // counterpart. Exercise both the traced and the drawn path.
    auto& solid=scene.solids.emplace_back();
    solid.origin={-4,-3,-1};
    solid.cellSize=1.f;
    solid.dimensions={8,6,1};
    auto cells=std::make_shared<NativeSolidPage>();
    for(unsigned y=0;y<6;++y)for(unsigned x=0;x<8;++x) {
        auto& cell=cells->cells[x+8*y];
        cell.rgba=x<4?0xff1f140au:0xff9299a4u;
        cell.normal=cell.shadingNormal=127u<<16;
        cell.surface=(NativeSolidCell::Occupied<<24)|(255u<<16)|183u;
    }
    solid.pages.push_back(cells);
    for(bool trace:{false,true}) {
        view.traceSolidVoxels=trace;
        draw.object=solid.object="building-abcdef01234567";
        const auto tagged=sample(0,0);
        draw.object=solid.object="ordinary-wall";
        const auto plain=sample(0,0);
        require(tagged.depth==plain.depth&&tagged.objectIds==plain.objectIds,
            "generated wall material changed depth or identity");
        require(tagged.rgba!=plain.rgba,"generated wall with ORM missed its material pass");
        if(trace)require(tagged.solidFallbackObjects.empty()&&tagged.solidInstances>0,
            "facade regression did not exercise a traced wall");
    }
}

void verifyGroundDeposits(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    auto& ground=scene.solids.emplace_back();
    ground.object="weather-deposition-ground";
    ground.terrain=true;
    ground.origin={-4.f,-1.f,-4.f};
    ground.cellSize=1.f;
    ground.dimensions={8,1,8};
    auto page=std::make_shared<NativeSolidPage>();
    for(size_t z=0;z<8;++z)for(size_t x=0;x<8;++x) {
        auto& cell=page->cells[x+64*z];
        cell.rgba=0xff49545bu;
        cell.normal=cell.shadingNormal=127u<<8;
        cell.surface=(NativeSolidCell::Occupied<<24)|(255u<<16)|185u;
    }
    ground.pages.push_back(page);
    auto view=nativePerspectiveView({0,8,3},{0,0,0},.69f,1.6f,.05f,80.f);
    view.layer=NativeVoxelLayer::BaseColor;
    const auto capture=[&](float wetness,float ice) {
        scene.weather.surfaceWetness=wetness;
        scene.weather.snowCover=ice;
        renderer.resetHistory();
        return renderer.render(scene,view);
    };
    const auto dry=capture(0,0);
    scene.weather.windSpeedMps=8.f;
    scene.weather.windAzimuthDegrees=35.f;
    const auto postRain=capture(.93f,0);
    scene.weather.windAzimuthDegrees=151.f;
    const auto shiftedWind=capture(.93f,0);
    require(postRain.motion.size()==4*postRain.depth.size(),"missing motion readback");
    for(size_t i=3;i<postRain.motion.size();i+=4)
        require(postRain.motion[i]==0.f||postRain.motion[i]==1.f,"wetness tag escaped into motion readback");
    require(shiftedWind.rgba==postRain.rgba,"a wind shift moved residual puddles on flat terrain");
    const auto thinSnow=capture(0,.48f);
    const auto deepSnow=capture(0,.93f);
    const auto repeated=capture(0,.93f);
    require(repeated.rgba==deepSnow.rgba,"fixed weather and terrain produced unstable deposit coverage");
    require(postRain.solidUploadBytes==0&&thinSnow.solidUploadBytes==0&&deepSnow.solidUploadBytes==0,
        "a deposit-only change uploaded the terrain's geometry");
    for(const auto* coated:{&postRain,&thinSnow,&deepSnow})
        require(coated->depth==dry.depth&&coated->objectIds==dry.objectIds,
            "ground deposits modified geometric depth or object identity");

    size_t samples=0,wetPixels=0,snowPixels=0;
    double lightSnow=0.,heavySnow=0.;
    for(size_t i=0;i<dry.objectIds.size();++i)if(dry.objectIds[i]) {
        const auto channel=4*i+1;
        require(std::isfinite(postRain.rgba[channel])&&std::isfinite(deepSnow.rgba[channel]),
            "ground deposition produced a non-finite color");
        ++samples;
        wetPixels+=dry.rgba[channel]-postRain.rgba[channel]>.005f;
        snowPixels+=deepSnow.rgba[channel]-dry.rgba[channel]>.03f;
        lightSnow+=thinSnow.rgba[channel];
        heavySnow+=deepSnow.rgba[channel];
    }
    require(samples>3000&&wetPixels>samples/3,"water residue vanished after precipitation stopped");
    require(snowPixels>samples/2&&heavySnow>lightSnow+.03*double(samples),
        "increasing snow load did not increase the visible deposit");
}

void verifyRegionalCloudDeck() {
    NativeVoxelScene scene;
    scene.anchor={25.0747,121.5422,20,0};
    scene.weather.cloudCover=.92f;
    scene.weather.cloudBaseM=1200.f;
    scene.weather.cloudTopM=3100.f;
    const auto cumulus=evaluateNativeEnvironment(nativeEnvironmentInput(scene)).clouds;
    scene.weather.overcast=.96f;
    const auto deck=evaluateNativeEnvironment(nativeEnvironmentInput(scene)).clouds;
    require(cumulus&&deck&&!cumulus->objects.empty()&&!deck->objects.empty(),"regional cloud witness is empty");
    const auto bySeed=[](const NativeCloudView& field,const NativeCloudObject& reference) -> const NativeCloudObject& {
        const auto match=std::find_if(field.objects.begin(),field.objects.end(),[&](const auto& cloud) {
            return cloud.shape[2]==reference.shape[2]&&cloud.shape[3]==reference.shape[3];
        });
        require(match!=field.objects.end(),"overcast changed a regional cloud's identity");
        return *match;
    };
    const auto& fair=cumulus->objects.front();
    const auto& layer=bySeed(*deck,fair);
    require(fair.stratiform==0.f&&layer.stratiform==1.f&&layer.radiiAndReach[0]>1.5f*fair.radiiAndReach[0],
        "overcast did not widen the detached cumulus into an overlapping layer");
    scene.weather.overcast=.57f;
    const auto transition=evaluateNativeEnvironment(nativeEnvironmentInput(scene)).clouds;
    const auto detached=std::count_if(transition->objects.begin(),transition->objects.end(),[](const auto& cloud) {
        return cloud.stratiform==0.f;
    });
    const auto layered=std::count_if(transition->objects.begin(),transition->objects.end(),[](const auto& cloud) {
        return cloud.stratiform==1.f;
    });
    require(detached>0&&layered>0&&size_t(detached+layered)*2>transition->objects.size(),
        "most transitional clouds still need both density profiles");
    scene.weather.overcast+=.0001f;
    const auto following=evaluateNativeEnvironment(nativeEnvironmentInput(scene)).clouds;
    for(const auto& cloud:transition->objects) {
        const auto& next=bySeed(*following,cloud);
        require(std::abs(next.stratiform-cloud.stratiform)<.002f&&
            std::abs(next.radiiAndReach[0]-cloud.radiiAndReach[0])<12.f,
            "staggering a cloud transition introduced a discontinuous morph");
    }
    scene.weather.overcast=.96f;
    scene.weather.rainMmHour=30.f;
    const auto rain=evaluateNativeEnvironment(nativeEnvironmentInput(scene)).clouds;
    scene.weather.rainMmHour=0.f;scene.weather.snowMmHour=5.f;
    const auto snow=evaluateNativeEnvironment(nativeEnvironmentInput(scene)).clouds;
    const auto& rainLayer=bySeed(*rain,fair);
    const auto& snowLayer=bySeed(*snow,fair);
    require(rainLayer.radiiAndReach[1]>1.4f*layer.radiiAndReach[1]&&
        rainLayer.centerAndDensity[3]>layer.centerAndDensity[3]&&snowLayer.radiiAndReach[1]<layer.radiiAndReach[1],
        "regional dry, rain and snow cloud profiles lost distinct vertical extent or optical depth");
    scene.weather.snowMmHour=0.f;
    auto drift=nativeEnvironmentInput(scene);
    drift.timeSeconds=300.;
    drift.windTravelEastNorthM=std::array{500.,0.};
    const auto advected=evaluateNativeEnvironment(drift).clouds;
    const auto& moved=bySeed(*advected,fair);
    require(moved.centerAndDensity[1]==layer.centerAndDensity[1]&&moved.centerAndDensity[3]==layer.centerAndDensity[3]&&
        std::abs(moved.centerAndDensity[0]-layer.centerAndDensity[0])>200.f,
        "regional cloud deck recycled its vertical density or failed to follow integrated wind travel");

    scene.weather.cloudCover=.78f;
    scene.weather.overcast=.82f;
    scene.weather.snowMmHour=.7f;
    const auto lightSnow=evaluateNativeEnvironment(nativeEnvironmentInput(scene)).clouds;
    require(lightSnow&&!lightSnow->objects.empty()&&lightSnow->objects.front().stratiform==1.f,
        "the light snow preset evaluated both density kernels for a nearly complete deck");
}

void verifyBreakerVolume(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    auto& ocean=scene.ocean.emplace();
    ocean.halfExtentM=256;
    ocean.absorption={.30f,.06f,.034f};
    ocean.scattering={.02f,.04f,.05f};
    ocean.hulls.push_back({7,{-17.f,0.f},{1,0},{10,0},40,8,3});
    auto view=nativePerspectiveView({6,3,12},{0,.58f,0},.63f,1.6f,.05f,180.f);
    renderer.resetHistory();
    const auto initial=renderer.render(scene,view);
    require(initial.waterGpuSteps==97,"moving hull did not seed the particle and shallow fields");
    scene.timeSeconds+=1./24.;
    ocean.hulls.front().center[0]+=10.f/24.f;
    const auto advance=renderer.render(scene,view);
    require(advance.waterGpuSteps==2,"roller timeline did not advance with the water clock");
    // Isolate the volume on an identical, stationary wave and spray state.
    const auto roller=renderer.render(scene,view);
    view.showBreakerVolume=false;
    const auto base=renderer.render(scene,view);
    view.showBreakerVolume=true;
    const auto restored=renderer.render(scene,view);
    require(!base.waterGpuSteps&&!restored.waterGpuSteps&&roller.rgba==restored.rgba,
        "paused roller field changed when toggling the volume");
    require(roller.depth==base.depth&&roller.objectIds==base.objectIds,
        "optical breaker layer altered depth or object identity");
    size_t changed=0;
    for(size_t i=0;i<roller.rgba.size();i+=4) {
        require(std::isfinite(roller.rgba[i])&&std::isfinite(roller.rgba[i+1])&&std::isfinite(roller.rgba[i+2]),
            "non-finite roller radiance");
        if(std::abs(roller.rgba[i+1]-base.rgba[i+1])>.01f)++changed;
    }
    require(changed>40&&changed<roller.depth.size()/2,"missing or unbounded local 3D breaker lighting");
    scene.timeSeconds=0.;
    ocean.hulls.front().center[0]=-17.f;
    const auto rewind=renderer.render(scene,view);
    require(rewind.waterGpuSteps==97&&rewind.rgba==initial.rgba,"rewinding kept stale breaker particles");
    ocean.hulls.clear();
    const auto clear=renderer.render(scene,view);
    view.showBreakerVolume=false;
    require(!clear.waterGpuSteps&&clear.rgba==renderer.render(scene,view).rgba,"inactive region retained spray");
    std::cout<<"3D breaker coverage "<<changed<<" pixels, pause, rewind, depth and identities confirmed\n";
}

void verifyOffscreenWaterReflection(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    auto& ocean=scene.ocean.emplace();
    ocean.halfExtentM=64.f;
    ocean.absorption={.30f,.06f,.034f};
    ocean.scattering={.02f,.04f,.05f};
    const auto view=nativePerspectiveView({0,2,0},{0,0,-3.5f},.55f,1.6f,.04f,100.f);
    renderer.resetHistory();
    const auto baseline=renderer.render(scene,view);
    require(!baseline.oceanHistoryEligible,"first water frame borrowed a stale reflection");
    if(baseline.oceanCompute&&!std::getenv("VSGRAYSIM_NO_OCEAN_HISTORY")) {
        scene.timeSeconds+=1./30.;
        const auto moving=renderer.render(scene,view);
        require(moving.oceanHistoryEligible,"continuous water timeline lost reflection history");
        const auto paused=renderer.render(scene,view);
        require(!paused.oceanHistoryEligible,"paused water reused a time-varying reflection");
        require(moving.depth==paused.depth&&moving.objectIds==paused.objectIds,
            "reflection reprojection modified water depth or identity");
        for(size_t i=0;i<moving.rgba.size();++i)
            require(std::isfinite(moving.rgba[i])&&std::abs(moving.rgba[i]-paused.rgba[i])<
                .001f+.05f*std::abs(paused.rgba[i]),"water history escaped the current radiance neighbourhood");
        scene.timeSeconds+=1./30.;
        auto changed=view;
        changed.exposure=2.f;
        require(renderer.render(scene,changed).oceanHistoryEligible,"display exposure invalidated linear history");
        scene.timeSeconds+=1./30.;
        scene.weather.rainMmHour=22.f;
        require(!renderer.render(scene,changed).oceanHistoryEligible,"weather cut kept stale sky reflection");
        scene.timeSeconds+=1./30.;
        scene.weather.rainMmHour=22.1f;
        require(renderer.render(scene,changed).oceanHistoryEligible,"smooth rain change discarded stable history");
        scene.timeSeconds+=1./30.;
        ocean.absorption[0]+=.2f;
        require(!renderer.render(scene,changed).oceanHistoryEligible,"water optics change kept stale reflection");
        scene.timeSeconds+=1./30.;
        changed.skyParametersValid=true;
        require(!renderer.render(scene,changed).oceanHistoryEligible,"sky activation kept stale reflection");
        scene.timeSeconds+=1./30.;
        changed.moonDirection={0,1,0};
        require(!renderer.render(scene,changed).oceanHistoryEligible,"moon change kept stale reflection");
        scene.timeSeconds+=1./30.;
        scene.weather.rainMmHour=0.f;
        ocean.absorption[0]=.30f;
        renderer.render(scene,view);
        scene.timeSeconds+=1./30.;
        auto cut=nativePerspectiveView({0,2,0},{3,0,-1},.55f,1.6f,.04f,100.f);
        require(!renderer.render(scene,cut).oceanHistoryEligible,"camera cut kept a stale reflection");
        renderer.resetHistory();
        scene.timeSeconds+=1./30.;
        require(!renderer.render(scene,cut).oceanHistoryEligible,"reset kept water history");
        scene.timeSeconds=0.;
    }

    auto& solid=scene.solids.emplace_back();
    solid.object="offscreen-reflector";
    solid.origin={-.6f,2.02f,-8.6f};
    solid.cellSize=.15f;
    solid.dimensions={8,8,8};
    auto page=std::make_shared<NativeSolidPage>();
    for(auto& cell:page->cells) {
        cell.rgba=0xff1245f8u;
        cell.surface=NativeSolidCell::Occupied<<24|0x00ff0090u;
    }
    solid.pages.push_back(page);
    ++scene.revision;
    renderer.resetHistory();
    const auto reflected=renderer.render(scene,view);
    require(baseline.depth==reflected.depth&&baseline.objectIds==reflected.objectIds,
        "reflection witness unexpectedly entered the primary camera");
    const auto centre=(100*320+160)*4;
    const float beforeContrast=baseline.rgba[centre]-baseline.rgba[centre+2];
    const float afterContrast=reflected.rgba[centre]-reflected.rgba[centre+2];
    require(afterContrast>beforeContrast+.003f,
        "offscreen solid did not change the centre water reflection");
}

void verifyLandSkyReflection(NativeVoxelRenderer& renderer) {
    // No water and no primary view of the cloud. The only way to see
    // the bank is through the specular lobe of a vertical pane.
    NativeVoxelScene scene;
    auto page=std::make_shared<NativeGeometryPage>();
    page->vertices={{{-4,-3,0},{0,0,1},{0,0}},{{4,-3,0},{0,0,1},{1,0}},
                    {{4,3,0},{0,0,1},{1,1}},{{-4,3,0},{0,0,1},{0,1}}};
    page->indices={0,1,2,0,2,3};
    page->sphere=nativePageSphere(*page);
    scene.geometry.push_back(page);
    auto& pane=scene.draws.emplace_back();
    pane.object="sky-witness";
    pane.surface={1.f,.12f,0.f,0.f};
    auto view=nativePerspectiveView({0,-1.5f,5},{0,0,0},.62f,1.6f,.05f,1800.f);
    view.layer=NativeVoxelLayer::Specular;
    auto chart=std::make_shared<NativeCloudView>();
    view.clouds=chart;
    renderer.resetHistory();
    const auto clear=renderer.render(scene,view);
    auto bank=std::make_shared<NativeCloudView>(*chart);
    bank->objects.push_back({{0,165,-490,.64f},{245,110,155,390},{1,0,.33f,.72f}});
    view.clouds=bank;
    const auto cloudy=renderer.render(scene,view);
    const auto repeated=renderer.render(scene,view);
    require(cloudy.cloudVisibleObjects==0&&cloudy.depth==clear.depth&&cloudy.objectIds==clear.objectIds,
            "sky witness changed a primary hit");
    require(!cloudy.skyRadianceReused&&repeated.skyRadianceReused,
            "land sky cache did not invalidate and reuse on matching inputs");
    require(cloudy.rgba==repeated.rgba,"static environment reflection flickered");
    auto affected=[](const auto& a,const auto& b) {
        size_t count=0;
        for(size_t i=0;i<a.depth.size();++i)if(a.depth[i]>0.f) {
            float diff=std::abs(a.rgba[4*i+1]-b.rgba[4*i+1]);
            require(std::isfinite(diff),"non-finite reflected environment");
            count+=diff>1.e-4f;
        }
        return count;
    };
    require(affected(clear,cloudy)>100,"offscreen cloud absent from land specular pass");
    view.sunDirection={-.75f,.56f,.35f};
    const auto moved=renderer.render(scene,view);
    require(!moved.skyRadianceReused&&affected(cloudy,moved)>100,
            "sun motion retained stale surface radiance");
    // Keep the same chart and atlas path in both images so a change
    // between analytic and cached clear sky cannot satisfy this test.
    auto thin=std::make_shared<NativeCloudView>(*bank);
    thin->objects.front().centerAndDensity[3]=1.e-8f;
    view.clouds=thin;
    const auto emptyBank=renderer.render(scene,view);
    require(affected(emptyBank,moved)>100,"reflected cloud ignored object density");

    view.clouds=chart;
    auto field=std::make_shared<PublishedCloudVolume>();
    field->size={21,17,19};
    field->origin={-1250,150,-2280};
    field->cellMetres=120.f;
    field->liquidMin=field->origin;
    field->liquidMax={1270,2190,0};
    field->liquidKgM3.assign(21*17*19,0.f);
    view.publishedCloud=field;
    const auto dry=renderer.render(scene,view);
    auto liquid=std::make_shared<PublishedCloudVolume>(*field);
    ++liquid->revision;
    liquid->liquidKgM3.assign(21*17*19,.00013f);
    view.publishedCloud=liquid;
    const auto wet=renderer.render(scene,view);
    const auto frozen=renderer.render(scene,view);
    require(wet.depth==dry.depth&&wet.objectIds==dry.objectIds&&affected(dry,wet)>100,
            "offscreen published cloud missing from land reflection");
    require(!wet.skyRadianceReused&&frozen.skyRadianceReused&&frozen.rgba==wet.rgba,
            "published sky revision ignored or unstable");
    std::cout<<"offscreen object / published cloud changed "<<affected(emptyBank,moved)
             <<" / "<<affected(dry,wet)<<" specular pixels on land\n";
}

void verifyPublishedCloudRevisions(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    auto chart=std::make_shared<NativeCloudView>();
    auto view=nativePerspectiveView({0,10,0},{0,10,-50},.65f,1.6f,.1f,1200.f);
    view.clouds=chart;
    auto field=std::make_shared<PublishedCloudVolume>();
    // Include a partially filled last brick in every axis.
    field->size={21,17,19};
    field->origin={-42,-24,20};
    field->cellMetres=4.f;
    field->liquidMin=field->origin;
    field->liquidMax={42,44,96};
    field->liquidKgM3.assign(21*17*19,.00013f);
    view.publishedCloud=field;
    const auto first=renderer.render(scene,view);
    require(renderer.render(scene,view).rgba==first.rgba,"paused cloud lighting changed at fixed camera");
    auto edit=std::make_shared<PublishedCloudVolume>(*field);
    ++edit->revision;
    for(int z=0;z<6;++z)for(int y=6;y<12;++y)for(int x=8;x<13;++x)
        edit->liquidKgM3[(z*17+y)*21+x]=0.f;
    view.publishedCloud=edit;
    const auto patched=renderer.render(scene,view);
    require(patched.rgba!=first.rgba,"edited water did not affect visible cloud");
    view.publishedCloud.reset();
    renderer.render(scene,view);
    view.publishedCloud=edit;
    require(renderer.render(scene,view).rgba==patched.rgba,"incremental cloud lighting differs from full rebuild");
    auto waterView=nativePerspectiveView({0,12,0},{0,0,-25},.35f,1.6f,.1f,1200.f);
    waterView.clouds=chart;
    scene.ocean.emplace().halfExtentM=4000.f;
    renderer.resetHistory();
    const auto open=renderer.render(scene,waterView);
    auto bank=std::make_shared<PublishedCloudVolume>(*field);
    bank->origin={-1250,150,0};bank->cellMetres=120.f;
    bank->liquidMin=bank->origin;bank->liquidMax={1270,2190,2280};
    waterView.publishedCloud=bank;
    renderer.resetHistory();
    const auto reflection=renderer.render(scene,waterView);
    require(open.depth==reflection.depth&&open.objectIds==reflection.objectIds,"cloud changed water geometry");
    require(open.rgba!=reflection.rgba,"offscreen published cloud missing from water radiance");
}

void verifyLightning(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={25.0747,121.5422,20,0};
    scene.weather.utcHours=12.5;
    scene.weather.cloudBaseM=640;
    scene.weather.cloudTopM=8100;
    scene.weather.cloudCover=.80f;
    scene.weather.overcast=.84f;
    scene.weather.lightningActivity=1.f;
    const auto event=vsgraysim::weather::stormLightning(0,scene.anchor[0],scene.anchor[1],1.,640.);
    require(event.has_value()&&!vsgraysim::weather::stormLightning(0,scene.anchor[0],scene.anchor[1],0.,640.),
        "weather activity did not gate the deterministic discharge");
    const auto changedHeight=vsgraysim::weather::stormLightningCandidate(0,scene.anchor[0],scene.anchor[1],1100.);
    require(event->seconds==changedHeight.seconds&&event->eastM==changedHeight.eastM&&
        event->northM==changedHeight.northM,"changing cloud base moved the event clock or geographic position");
    scene.timeSeconds=event->seconds+.014;
    const auto atmosphere=evaluateNativeEnvironment(nativeEnvironmentInput(scene));
    require(atmosphere.lightning.radiance>.25f&&atmosphere.clouds,"storm event is missing its flash or cloud volume");
    auto view=nativePerspectiveView({0,160,0},atmosphere.lightning.upper,.8f,1.6f,.2f,16000.f);
    applyNativeEnvironment(view,atmosphere);
    auto noFlash=view;
    noFlash.lightning={};
    renderer.resetHistory();
    const auto dark=renderer.render(scene,noFlash);
    const auto lit=renderer.render(scene,view);
    require(dark.depth==lit.depth&&dark.objectIds==lit.objectIds,
        "lightning changed object ID or reverse depth");
    size_t brightPixels=0;
    for(size_t i=2;i<dark.rgba.size();i+=4)brightPixels+=lit.rgba[i]-dark.rgba[i]>.03f;
    require(brightPixels>75,"discharge did not light background clouds or sky");
    const auto after=renderer.render(scene,noFlash);
    if(lit.cloudTemporalResolved)
        require(lit.cloudHistoryReused&&after.cloudHistoryReused,
            "transient lightning invalidated the reusable unlit cloud history");
    size_t returnedPixels=0;
    for(size_t i=2;i<after.rgba.size();i+=4)returnedPixels+=lit.rgba[i]-after.rgba[i]>.03f;
    require(returnedPixels>75,"lightning history leaked into the following unlit frame");
    const auto decay=vsgraysim::weather::stormFlashRadiance(*event,event->seconds+.37);
    require(decay==0.f,"lightning persisted past the pulse series");

    const auto archive=std::filesystem::temp_directory_path()/
        ("voxel-storm-weather-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".vxdraw");
    struct Remove {std::filesystem::path path;~Remove(){std::error_code error;std::filesystem::remove(path,error);}} cleanup{archive};
    writeNativeVoxelScene(archive,scene);
    const auto restored=readNativeVoxelScene(archive);
    require(evaluateNativeEnvironment(nativeEnvironmentInput(restored)).lightning.radiance==
        atmosphere.lightning.radiance,"archive reopen changed the event or pulse phase");
    std::cout<<"storm changed "<<brightPixels<<" blue channel pixels while preserving depth and IDs\n";
}

void verifyPlanetaryWeather(NativeVoxelRenderer& renderer) {
    NativeVoxelScene scene;
    scene.anchor={0.,0.,0.,0.};
    scene.weather.utcDate={2026,3,20};
    scene.weather.utcHours=0.;
    const auto chart=nativeEarthChart(scene.anchor);
    const auto ground=nativeEarthChart({0.,135.,0.,0.});
    const auto local=[&](const NativeEarthVector& p) {
        const auto projected=chart.toLocal(ground.toEcef(p));
        return NativeVec3{float(projected[0]),float(projected[1]),float(projected[2])};
    };
    const auto north=local({0,0,-1.e5}),centre=local({0,0,0});
    const auto eye=local({0,400000,0});
    const NativeVec3 normal{(eye[0]-centre[0])/400000.f,(eye[1]-centre[1])/400000.f,
        (eye[2]-centre[2])/400000.f};
    const NativeVec3 up{north[0]-centre[0],north[1]-centre[1],north[2]-centre[2]};
    auto geometry=std::make_shared<NativeGeometryPage>();
    geometry->vertices={{local({-90000,0,-90000}),normal,{0,0}},{local({-90000,0,90000}),normal,{0,1}},
        {local({90000,0,90000}),normal,{1,1}},{local({90000,0,-90000}),normal,{1,0}}};
    geometry->indices={0,1,2,0,2,3};
    geometry->sphere=nativePageSphere(*geometry);
    scene.geometry.push_back(geometry);
    auto& draw=scene.draws.emplace_back();
    draw.object="daylit-ground-witness";
    draw.tint={.48f,.48f,.48f,1.f};

    auto input=nativeEnvironmentInput(scene);
    input.planetaryContext=true;
    input.observerHeightM=400000.f;
    input.drawClouds=false;
    const auto environment=evaluateNativeEnvironment(input);
    require(environment.sunlight[0]==0.f&&environment.planetaryBlend==1.f,
        "planetary lighting witness did not put the scene anchor at night");
    auto view=nativePerspectiveView(eye,centre,up,.61f,1.6f,10.f,25000000.f);
    applyNativeEnvironment(view,environment);
    view.layer=NativeVoxelLayer::Direct;
    auto nightAnchor=view;
    nightAnchor.planetaryBlend=0.f;
    renderer.resetHistory();
    const auto old=renderer.render(scene,nightAnchor);
    renderer.resetHistory();
    const auto direct=renderer.render(scene,view);
    require(old.depth==direct.depth&&old.objectIds==direct.objectIds,
        "day-night terminator affected geometric outputs");
    size_t daylightPixels=0;
    for(size_t i=0;i<direct.depth.size();++i)
        daylightPixels+=direct.objectIds[i]>0u&&direct.rgba[4*i]>.025f&&old.rgba[4*i]<.001f;
    require(daylightPixels>500,"planetary daytime geometry lost sunlight when the scene anchor was at night");

    view.layer=NativeVoxelLayer::Combined;
    renderer.resetHistory();
    const auto clear=renderer.render(scene,view);
    input.drawClouds=true;
    input.cloudCover=.97f;
    applyNativeEnvironment(view,evaluateNativeEnvironment(input));
    renderer.resetHistory();
    const auto clouds=renderer.render(scene,view);
    require(clouds.depth==clear.depth&&clouds.objectIds==clear.objectIds,
        "orbital clouds changed geometric outputs");
    size_t brighterClouds=0;
    for(size_t i=0;i<clouds.depth.size();++i)
        brighterClouds+=clouds.objectIds[i]>0u&&clouds.rgba[4*i]-clear.rgba[4*i]>.025f;
    require(brighterClouds>300,"planetary cloud layer did not reach the terrain image");
    input.timeSeconds=3600.;
    applyNativeEnvironment(view,evaluateNativeEnvironment(input));
    renderer.resetHistory();
    const auto downwind=renderer.render(scene,view);
    require(downwind.depth==clouds.depth&&downwind.rgba!=clouds.rgba,
        "planetary clouds did not move with wind at the same UTC and camera");
    std::cout<<"planetary sunlight reached "<<daylightPixels<<" terrain pixels and clouds reached "
        <<brighterClouds<<" terrain pixels while preserving depth and IDs\n";
}
}

int main(int argc,char** argv) try {
    using namespace vsgraysim::render;
    if(argc==2&&std::string_view(argv[1])=="--computed-views"){
        NativeVoxelRenderer first({320,200}),second({320,200});
        require(first.deviceId()==second.deviceId(),"viewports do not share a device");
        NativeVoxelScene scene;
        auto& ocean=scene.ocean.emplace();
        ocean.halfExtentM=128.f;
        ocean.waves.push_back({.32f,.18f,1.f,0.f,1.3,0.2});
        ocean.waves.push_back({.12f,.42f,0.f,1.f,2.1,0.4});
        auto view=nativePerspectiveView({0,2,0},{0,0,-3.5f},.55f,1.6f,.04f,100.f);
        first.enqueue(scene,view);
        second.enqueue(scene,view);
        auto cold=first.collect(),hit=second.collect();
        if(!cold.oceanCompute)return 77;
        require(!cold.skyRadianceReused&&!cold.oceanSpectrumReused&&hit.skyRadianceReused&&hit.oceanSpectrumReused,
            "sky or spectrum was not shared between queued views");
        require(cold.opticalTableUploadBytes==19456&&hit.opticalTableUploadBytes==0,
            "static optical tables were not resident across views");
        require(cold.rgba==hit.rgba&&cold.depth==hit.depth&&cold.objectIds==hit.objectIds&&cold.motion==hit.motion,
            "cached water altered output");
        require(cold.computedResidentBytes>0&&cold.computedResidentBytes==hit.computedResidentBytes&&
            hit.computedResidentBytes<=hit.computedBudgetBytes,"duplicate device storage");
        view.sunDirection={-.6f,.8f,0};
        const auto sun=second.render(scene,view);
        require(!sun.skyRadianceReused&&sun.oceanSpectrumReused,"sun edit invalidated the wrong field");
        ocean.waves[0].phase+=.7;
        const auto phase=first.render(scene,view);
        require(phase.skyRadianceReused&&!phase.oceanSpectrumReused,"wave phase invalidated the wrong field");
        auto shifted=nativePerspectiveView({3,2,0},{3,0,-3.5f},.55f,1.6f,.04f,100.f);
        shifted.sunDirection=view.sunDirection;
        const auto moved=second.render(scene,shifted);
        require(moved.skyRadianceReused&&!moved.oceanSpectrumReused,"wave origin not tracked independently");
        scene=occluder();
        view=nativePerspectiveView({0,0,0},{0,0,-1},1.1f,1.6f,.04f,6000.f);
        view.layer=NativeVoxelLayer::Direct;
        view.sunDirection={0,.8f,.6f};
        view.sunlight={1,1,1};
        view.sunlightBeforeClouds=view.sunlight;
        for(int i=0;i<6;++i) {
            auto field=std::make_shared<NativeCloudView>();
            field->objects.push_back({{.125f*i,405,-303.75f,.35f},{64,38,55,154},{1,0,.27f,.31f},0,1});
            view.clouds=field;
            scene.timeSeconds=i/30.;
            first.enqueue(scene,view);
            second.enqueue(scene,view);
            auto source=first.collect(),copy=second.collect();
            require(source.cloudShadowTilesUpdated>0&&!source.cloudShadowReused&&copy.cloudShadowReused&&
                !copy.cloudShadowTilesUpdated&&source.rgba==copy.rgba,"cloud shadow product mismatch");
            require(!source.opticalTableUploadBytes&&!copy.opticalTableUploadBytes,"optical tables re-uploaded");
        }
        auto field=std::make_shared<PublishedCloudVolume>();
        field->size={21,17,19};
        field->origin={-1250,150,-2280};
        field->cellMetres=120.f;
        field->liquidMin=field->origin;
        field->liquidMax={1270,2190,0};
        field->liquidKgM3.assign(21*17*19,.00013f);
        for(int i=0;i<3;++i) {
            if(i==1)view.sunDirection={.6f,.8f,0};
            if(i==2) {
                field=std::make_shared<PublishedCloudVolume>(*field);
                // Unhashed input with unchanged external revision.
                field->liquidKgM3[3000]=.0003f;
            }
            view.publishedCloud=field;
            first.enqueue(scene,view);
            second.enqueue(scene,view);
            auto source=first.collect(),copy=second.collect();
            require(source.cloudDensityReused==(i==1)&&copy.cloudDensityReused,
                    "published density key ignored liquid data or depended on sun direction");
            require(!source.cloudOpticsReused&&copy.cloudOpticsReused&&source.rgba==copy.rgba,
                    "published lighting was stale or recomputed");
            require(!source.cloudShadowReused&&copy.cloudShadowReused,"published ground shadow was stale");
        }
        std::cout<<first.deviceName()<<" shared optical tables, density, lighting, deep shadows, sky + spectrum bytes="<<hit.computedResidentBytes
            <<" budget="<<hit.computedBudgetBytes<<" identical RGBA, depth, motion and IDs, selective refresh OK\n";
        return 0;
    }
    // Exercise the full 64-slot atlas before another viewport splits
    // the per-device page budget. Low-memory devices still use the cap.
    verifyCloudGuideEdges();
    NativeVoxelRenderer renderer({320,200});
    const auto view=nativePerspectiveView({0,0,0},{0,0,-1},1.1f,1.6f,.04f,100.f);
    auto scene=occluder();
    const auto capture=[&] {
        renderer.resetHistory();
        return renderer.render(scene,view);
    };
    const auto dry=capture();
    scene.weather.rainMmHour=3.f;
    const size_t lightRainPixels=compareWeather(dry,capture(),0);
    scene.weather.rainMmHour=22.f;
    const auto rain=capture();
    const size_t rainyPixels=compareWeather(dry,rain);
    require(rainyPixels>2*lightRainPixels,"stronger rain did not add enough visible coverage");
    auto transportedView=view;
    transportedView.precipitationWindTravelXZ=std::array{15.,-9.};
    renderer.resetHistory();
    const auto transported=renderer.render(scene,transportedView);
    require(transported.rgba!=rain.rgba&&transported.depth==rain.depth&&transported.objectIds==rain.objectIds,
        "integrated wind travel did not move precipitation independently of depth and object IDs");
    scene.timeSeconds=.063;
    const auto moved=capture();
    require(moved.rgba!=rain.rgba&&moved.depth==rain.depth,"rain did not advect at fixed camera");
    scene.timeSeconds=0.;
    scene.weather.rainMmHour=0.f;
    scene.weather.snowMmHour=.55f;
    const size_t lightSnowPixels=compareWeather(dry,capture(),0);
    scene.weather.snowMmHour=5.f;
    const auto snow=capture();
    const size_t snowyPixels=compareWeather(dry,snow);
    require(snowyPixels>2*lightSnowPixels,"stronger snow did not add enough visible coverage");
    require(snow.rgba!=rain.rgba,"rain and snow should have distinct patterns");
    verifyDeepCloudShadow(renderer);
    verifyLocalMedium(renderer);
    verifyHydrometeorLayerCutoff(renderer);
    verifyWaterCloudCorona(renderer);
    verifyIceCloudHalo(renderer);
    verifyOvercastSky(renderer);
    {
        // Measure sub-FP16 night radiance using the long-exposure viewport.
        NativeVoxelRenderer nightRenderer({320,200},7000.f);
        verifyKaikouraSunset(nightRenderer);
        verifyNightSkyRadiance(nightRenderer);
        verifyLunarDiscFlux(nightRenderer);
        verifyCelestialDeckTransmission(nightRenderer);
    }
    verifyGroundDeposits(renderer);
    verifyWallFilm(renderer);
    verifyBreakerVolume(renderer);
    verifyOffscreenWaterReflection(renderer);
    verifyLandSkyReflection(renderer);
    verifyPublishedCloudRevisions(renderer);
    verifyLightning(renderer);
    verifyPlanetaryWeather(renderer);
    verifyRegionalCloudDeck();
    verifyCloudScreenCoverage();
    verifyMovingCloudFringe();
    std::cout<<renderer.deviceName()<<" light/strong rain pixels "<<lightRainPixels<<'/'<<rainyPixels
        <<", light/strong snow pixels "<<lightSnowPixels<<'/'<<snowyPixels
        <<", offscreen solid water reflection confirmed\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    const std::string_view message=error.what();
    if(message.find("no compatible Vulkan")!=message.npos||message.find("status -9")!=message.npos)return 77;
    return 1;
}
