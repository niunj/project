#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <vsgraysim/render/NativeVoxelLighting.h>
#include <chrono>
#include <thread>
#include "../lib/rendering/NativeShadowPages.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

using namespace vsgraysim::render;

namespace {
constexpr VkExtent2D extent{65,65};
// RGB9E5 stores these exact linear values with a shared exponent of 18.
constexpr NativeVec3 lampRadiance{4.f,.25f,.125f};
constexpr uint32_t packedLamp=256u|(16u<<9)|(8u<<18)|(18u<<27);

void check(bool predicate,const char* failure) {
    if(!predicate)throw std::runtime_error(failure);
}

void terrainShadowDemand() {
    // A narrow strip is in view, the rest of the terrain stretches 1 km to
    // either side. Light looks down and the camera looks along negative Z.
    NativeDirectionalShadow light{};
    light.pageGrid=NativeShadowPages::grid;
    light.right={1,0,0};light.up={0,0,-1};
    light.endsM={25,50,100,200};
    for(size_t i=0;i<light.clip.size();++i) {
        light.clip[i]={.01f,0,0,0, 0,0,.001f,0, 0,-.01f,0,0, 0,0,.5f,1};
        light.pageSizeM[i]=200./light.pageGrid;
        light.viewSlices[i]={{0,0,.5},{-.01,.01,-.001},{.01,.01,.001}};
    }
    const NativeMatrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    auto camera=identity;camera[11]=-1;camera[15]=0;
    const NativeShadowReceiver ground{{-1000,0,-15},{1000,1,-5},identity};
    const std::array blockers{
        NativeShadowCaster{{{-1,4,-8},{1,6,-6},identity},{11,0,0,0},0,1,7},
        NativeShadowCaster{{{-1,-8,-8},{1,-6,-6},identity},{12,0,0,0},0,1,8},
    };
    std::array<std::span<const NativeShadowCaster>,4> casters;
    casters.fill(blockers);
    NativeShadowPages cache;
    auto first=cache.prepare(light,camera,std::span(&ground,1),casters);
    const auto centre=6*NativeShadowPages::grid+6;
    check(first.pageTable[centre]!=0&&first.pageTable[centre]!=UINT32_MAX&&
        first.pageTable[centre+4]==0,"terrain shadow demand dropped a visible page or included distant offscreen terrain");
    for(const auto& draw:first.dirtyPages)
        check(draw.casters==std::vector<uint32_t>{7},"terrain below the visible receiver was drawn as a blocker");
    for(const auto& draw:first.dirtyPages)
        check(draw.cascade!=1&&draw.cascade!=2,"refreshed an unused intermediate shadow cascade");
    auto voxel=blockers[0];
    voxel.commandIndex=NativeShadowPages::voxelTag|17u;
    auto voxelSpans=casters;
    voxelSpans.fill(std::span(&voxel,1));
    const auto clipped=cache.prepare(light,camera,std::span(&ground,1),voxelSpans);
    check(!clipped.dirtyPages.empty(),"no voxel shadow coverage");
    for(const auto& draw:clipped.dirtyPages) {
        check(draw.voxelCasters.size()==1&&draw.voxelCasters.front().instance==17u&&
            draw.voxelCasters.front().scissor.extent.width<draw.rect.extent.width,"voxel shadow did not narrow its scissor");
    }
    cache.commit(first);
    auto repeated=cache.prepare(light,camera,std::span(&ground,1),casters);
    check(repeated.dirtyPages.empty()&&repeated.reusedPages==first.dirtyPages.size(),
        "static receiver did not retain its shadow pages");
}

void diagonalTerrainShadow() {
    const NativeMatrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    NativeDirectionalShadow light{};
    light.pageGrid=NativeShadowPages::grid;
    light.endsM={10,20,40,80};
    light.right={1,0,0};light.up={0,1,0};
    for(size_t i=0;i<light.clip.size();++i) {
        light.clip[i]=identity;
        light.pageSizeM[i]=2./light.pageGrid;
        light.viewSlices[i]={{0,0,0},{-2,-2,-2},{2,2,2}};
    }
    const NativeShadowReceiver ground{{-1,-1,.2f},{1,1,.2f},identity};
    // The strip runs corner to corner; its left edge is within the
    // neighbouring page's sampling gutter at the (8,9) corner.
    const float c=std::sqrt(.5f);
    const NativeMatrix rotation{c,c,0,0, -c,c,0,0, 0,0,1,0, 0,-.002f,0,1};
    const NativeShadowCaster strip{{{-.9f,-.0001f,.7f},{.9f,.0001f,.7f},rotation},{31,0,0,0},0,1,0};
    std::array<std::span<const NativeShadowCaster>,4> casters;
    casters.fill(std::span(&strip,1));
    NativeShadowPages cache;
    const auto result=cache.prepare(light,identity,std::span(&ground,1),casters);
    const auto page=[&](uint32_t x,uint32_t y){return result.pageTable[y*NativeShadowPages::grid+x];};
    check(page(9,3)==UINT32_MAX,"diagonal caster was submitted to a disjoint shadow page");
    check(page(9,9)!=UINT32_MAX&&page(9,9)!=0&&page(8,9)!=UINT32_MAX&&page(8,9)!=0,
        "shadow caster clipping removed an interior or gutter sample");
}

NativeSolidCell surface(uint32_t rgb,uint32_t coverage,uint32_t normal,uint32_t roughness,uint32_t flags,
                        uint32_t metal=0) {
    return {rgb|(coverage<<24),normal,roughness|(metal<<8)|(255u<<16)|(flags<<24),0.f,normal};
}

NativeSolidCell& cell(NativeSolidPage& page,uint32_t x,uint32_t y,uint32_t z) {
    return page.cells[x+8u*(y+8u*z)];
}

NativeSolidInstance solid(std::string name,std::shared_ptr<const NativeSolidPage> page) {
    NativeSolidInstance result;
    result.object=std::move(name);
    result.cellSize=1.f;
    result.dimensions={8,8,8};
    result.pages={std::move(page)};
    return result;
}

NativeVoxelScene ground(uint32_t reflectivity=0) {
    NativeVoxelScene scene;
    auto page=std::make_shared<NativeSolidPage>();
    for(uint32_t z=0;z<8;++z)for(uint32_t x=0;x<8;++x)
        cell(*page,x,0,z)=surface(0xc0c0c0u,255,127u<<8,reflectivity?16:170,NativeSolidCell::Occupied,reflectivity);
    scene.solids.push_back(solid("ground",page));
    return scene;
}

NativeSolidInstance blocker() {
    auto page=std::make_shared<NativeSolidPage>();
    for(uint32_t z=3;z<=4;++z)for(uint32_t x=5;x<=6;++x)
        cell(*page,x,2,z)=surface(0x404040u,255,127u<<8,170,NativeSolidCell::Occupied);
    return solid("blocker",page);
}

NativeVec3 centre(const NativeVoxelFrame& image) {
    const auto index=4u*(extent.width*(extent.height/2u)+extent.width/2u);
    check(image.depth[index/4u]>0.f,"background at fixture measurement pixel");
    return {image.rgba[index],image.rgba[index+1],image.rgba[index+2]};
}

void dielectricSpecularStrength(NativeVoxelRenderer& renderer,NativeVoxelView view) {
    view.layer=NativeVoxelLayer::Specular;
    view.skyLight={.25f,.25f,.25f};
    view.sunlight={};
    for(auto metal:{0u,255u}) {
        auto scene=ground(metal);
        const auto original=renderer.render(scene,view);
        auto page=std::make_shared<NativeSolidPage>(*scene.solids.front().pages.front());
        for(uint32_t z=0;z<8;++z)for(uint32_t x=0;x<8;++x)
            cell(*page,x,0,z).shadingNormal|=192u<<24;
        scene.solids.front().pages.front()=std::move(page);
        ++scene.revision;
        const auto weighted=renderer.render(scene,view);
        const auto before=centre(original),after=centre(weighted);
        const float ratio=metal?1.f:63.f/255.f;
        check(before[0]>.002f&&std::abs(after[0]/before[0]-ratio)<.03f,
            "specular strength did not affect the dielectric lobe independently of metal");
        check(original.depth==weighted.depth&&original.objectIds==weighted.objectIds&&original.motion==weighted.motion,
            "specular strength changed depth, motion or object identity");
    }
}

void roughEnvironmentResponse(NativeVoxelRenderer& renderer) {
    auto scene=ground();
    auto matte=std::make_shared<NativeSolidPage>(*scene.solids.front().pages.front());
    for(uint32_t z=0;z<8;++z)for(uint32_t x=0;x<8;++x)
        cell(*matte,x,0,z).surface=(cell(*matte,x,0,z).surface&~255u)|220u;
    scene.solids.front().pages.front()=std::move(matte);
    const auto sample=[&](NativeVec3 eye) {
        auto view=nativePerspectiveView(eye,{4.25f,1.f,4.25f},{0,0,-1},.6f,1.f,.1f,80.f);
        view.layer=NativeVoxelLayer::Specular;
        view.sunlight={};
        view.skyLight={1,1,1};
        return centre(renderer.render(scene,view))[0];
    };
    const float perpendicular=sample({4.25f,8.f,4.25f});
    const float grazing=sample({25.f,3.5f,4.25f});
    // A constant white environment gives about .019 and .063 for GGX
    // roughness .863, dielectric F0 .04 and view cosines 1 and .120.
    check(std::abs(perpendicular-.019f)<.009f&&std::abs(grazing-.063f)<.020f,
        "rough dielectric environment response disagrees with the GGX integral");
}

void tileLights(NativeVoxelView view) {
    if(std::getenv("VSGRAYSIM_REFERENCE_SURFACE_QUEUE"))return;
    NativeVoxelRenderer renderer({513,137});
    const auto scene=ground();
    view.layer=NativeVoxelLayer::Direct;
    view.sunlight={};
    view.pointLights={{{3.8f,1.6f,4.25f},{3,0,0},.05f,1.25f},
                      {{27,2,5},{1,1,1},.1f,2.f},
                      {{5.7f,1.5f,3.1f},{0,0,2},.08f,1.65f}};
    auto displaced=view;
    displaced.pointLights[0].position[0]+=40.f;
    const auto off=renderer.render(scene,displaced);
    const auto tiled=renderer.render(scene,view);
    check(off.rgba!=tiled.rgba,"moving a point light kept stale tile membership");
    setenv("VSGRAYSIM_REFERENCE_SURFACE_QUEUE","1",1);
    renderer.resetHistory();
    const auto reference=renderer.render(scene,view);
    unsetenv("VSGRAYSIM_REFERENCE_SURFACE_QUEUE");
    check(tiled.rgba==reference.rgba&&tiled.depth==reference.depth&&tiled.objectIds==reference.objectIds,
          "tiled light sphere clipping lost an illuminated receiver");
    check(tiled.surfaceTileCapacity>0&&reference.surfaceTileCapacity==0,"missing tile lighting control");
    check(reference.rgba[4*(68*513+256)]>.01f,"local light test missed the floor");
}

void shadows(NativeVoxelRenderer& renderer,NativeVoxelView view) {
    auto scene=ground();
    view.layer=NativeVoxelLayer::Direct;
    view.sunDirection={.6f,.8f,0};
    view.sunlight={8,8,8};
    const auto litFrame=renderer.render(scene,view);
    const auto sun=centre(litFrame);
    scene.solids.push_back(blocker());
    ++scene.revision;
    const auto shaded=centre(renderer.render(scene,view));
    check(sun[0]>.45f&&shaded[0]<sun[0]*.1f,"voxel blocker did not occlude direct sunlight");

    view.sunlight={};
    view.pointLights={{{6,4,4.2f},{30,30,30},.1f,12.f}};
    const auto pointShadow=centre(renderer.render(scene,view));
    scene.solids.pop_back();
    ++scene.revision;
    const auto point=centre(renderer.render(scene,view));
    check(point[0]>.1f&&pointShadow[0]<point[0]*.1f,"voxel blocker did not occlude the point light");

    auto clippedRoof=std::make_shared<NativeGeometryPage>();
    clippedRoof->vertices={{{5,3,3},{0,1,0},{0,0}},{{7,3,3},{0,1,0},{1,0}},
                           {{5,3,5},{0,1,0},{0,1}},{{7,3,5},{0,1,0},{1,1}}};
    clippedRoof->indices={0,2,1,1,2,3};
    clippedRoof->sphere=nativePageSphere(*clippedRoof);
    scene.geometry.push_back(clippedRoof);
    auto& roof=scene.draws.emplace_back();
    roof.object="clipped-roof";
    view.pointLights.clear();
    view.sunlight={8,8,8};
    ++scene.revision;
    const auto shadowedFrame=renderer.render(scene,view);
    const size_t receiver=(extent.height/2u)*extent.width+extent.width/2u;
    check(shadowedFrame.depth.at(receiver)==litFrame.depth.at(receiver)&&
        shadowedFrame.objects.at(shadowedFrame.objectIds.at(receiver))=="ground"&&
        centre(shadowedFrame)[0]<sun[0]*.15f,"clipped caster did not shadow the solid receiver");

    // Keep the roof and eye fixed. Only the nocturnal emitter turns; the
    // solar direction deliberately stays on the opposite side of the roof.
    view.sunlight={};
    view.sunDirection={-.6f,-.8f,0.f};
    view.moonDirection={.6f,.8f,0.f};
    view.moonlight={.002f,.002f,.002f};
    const auto moonShadow=renderer.render(scene,view);
    view.moonDirection[0]=-.6f;
    const auto moonLit=renderer.render(scene,view);
    check(moonShadow.depth.at(receiver)==moonLit.depth.at(receiver)&&centre(moonLit)[0]>1.e-5f&&
        centre(moonShadow)[0]<centre(moonLit)[0]*.15f,
        "night directional shadow did not move with the Moon across the stationary receiver");
}

// A surface-only receiver cannot use the solid self-shadow query. This
// forces the atlas path, including off-camera casters and page invalidation.
void voxelAtlasShadow(NativeVoxelRenderer& renderer,NativeVoxelView view) {
    NativeVoxelScene scene;
    auto groundPage=std::make_shared<NativeGeometryPage>();
    groundPage->vertices={{{0,1,0},{0,1,0},{0,0}},{{8,1,0},{0,1,0},{1,0}},
                          {{0,1,8},{0,1,0},{0,1}},{{8,1,8},{0,1,0},{1,1}}};
    groundPage->indices={0,2,1,1,2,3};
    groundPage->sphere=nativePageSphere(*groundPage);
    scene.geometry={groundPage};
    scene.draws.emplace_back().object="surface-receiver";
    view.layer=NativeVoxelLayer::Direct;
    view.sunDirection={.6f,.8f,0};
    view.sunlight={8,8,8};
    view.minimumSolidCellPixels=0;
    const auto lit=renderer.render(scene,view);
    scene.solids.push_back(blocker());
    // The alternate mesh is deliberately unrelated to the blocker.
    // Its content must not be uploaded or used to cast the shadow.
    auto alternate=std::make_shared<NativeGeometryPage>(*groundPage);
    for(auto& v:alternate->vertices)v.position[1]=5.f;
    alternate->sphere=nativePageSphere(*alternate);
    scene.geometry.push_back(alternate);
    auto& proxy=scene.draws.emplace_back();
    proxy.object="blocker";
    proxy.geometry=1;
    ++scene.contentRevision;
    const auto shaded=renderer.render(scene,view);
    check(shaded.voxelShadowPageDraws>0&&shaded.geometryUploadBytes==0&&
          centre(shaded)[0]<centre(lit)[0]*.2f,"solid did not replace mesh in the shadow atlas");
    const auto cached=renderer.render(scene,view);
    check(cached.voxelShadowPageDraws==0&&cached.shadowPagesReused&&
          centre(cached)==centre(shaded),"unchanged volume shadow was redrawn or lost");
    scene.solids[0].pose[12]+=16;
    ++scene.revision;
    const auto moved=renderer.render(scene,view);
    check(centre(moved)[0]>.9f*centre(lit)[0]&&!moved.solidUploadBytes,
          "moving the volume left a stale shadow or re-uploaded voxel pages");
}

void geometricTerminator(NativeVoxelRenderer& renderer,NativeVoxelView view) {
    auto scene=ground();
    auto page=std::make_shared<NativeSolidPage>(*scene.solids.front().pages.front());
    for(uint32_t z=0;z<8;++z)for(uint32_t x=0;x<8;++x)
        cell(*page,x,0,z).shadingNormal=76u|(102u<<8);
    scene.solids.front().pages.front()=page;
    view.layer=NativeVoxelLayer::Direct;
    view.sunlight={8,8,8};
    view.sunDirection={.8f,.6f,0.f};
    const auto raised=renderer.render(scene,view);
    view.sunDirection={std::sqrt(1.f-.03f*.03f),.03f,0.f};
    const auto grazing=renderer.render(scene,view);
    view.sunDirection[1]=-.03f;
    const auto shadow=renderer.render(scene,view);
    const float bright=centre(raised)[0],fading=centre(grazing)[0];
    check(bright>.45f&&fading>.01f&&fading<bright*.12f&&centre(shadow)[0]<.001f,
        "tilted shading normal retained a bright band at the geometric terminator");
    check(raised.depth==grazing.depth&&raised.objectIds==grazing.objectIds,
        "terminator correction changed geometry or object identity");

    auto profile=nativePerspectiveView({-4,2,4.25f},{4.25f,1,4.25f},.5f,1.f,.10f,80.f);
    profile.layer=NativeVoxelLayer::SurfaceNormal;
    const auto normal=centre(renderer.render(scene,profile));
    check(normal[0]>=.50f&&normal[1]>.9f,
        "a grazing view flipped the shading normal underneath the visible surface");
}

void absorption(NativeVoxelRenderer& renderer,NativeVoxelView view) {
    auto scene=ground();
    auto page=std::make_shared<NativeSolidPage>();
    constexpr auto glassFlags=NativeSolidCell::Contour|NativeSolidCell::Glass|NativeSolidCell::Thin;
    for(uint32_t z=0;z<8;++z)for(uint32_t x=0;x<8;++x) {
        cell(*page,x,2,z)=surface(0xffffffu,0,129u<<8,12,glassFlags);
        cell(*page,x,3,z)=surface(0xffffffu,0,127u<<8,12,glassFlags);
    }
    auto glass=solid("glass-pane",page);
    glass.glass=true;
    scene.solids.push_back(std::move(glass));
    auto geom=std::make_shared<NativeGeometryPage>();
    geom->vertices={{{0,3.5f,0},{0,1,0},{0,0}},{{8,3.5f,0},{0,1,0},{1,0}},{{0,3.5f,8},{0,1,0},{0,1}}};
    geom->indices={0,2,1};
    scene.geometry.push_back(geom);
    NativeSurfaceDraw material;
    material.object="glass-pane";
    material.transparent=true;
    material.glassThicknessM=.2f; // distinguish the recorded exit from the fallback path
    material.glassAttenuationDistanceM=1.f;
    scene.draws.push_back(material);

    view.layer=NativeVoxelLayer::Transmission;
    const auto clear=centre(renderer.render(scene,view));
    scene.draws[0].glassAttenuationColor={.5f,.8f,1.f};
    ++scene.revision;
    const auto filteredFrame=renderer.render(scene,view);
    const auto filtered=centre(filteredFrame);
    check(filteredFrame.solidPagesUploaded==0,"glass optics update rebuilt the solid page");
    check(clear[0]>.02f&&std::abs(filtered[0]/clear[0]-.5f)<.06f&&
        std::abs(filtered[1]/clear[1]-.8f)<.06f&&std::abs(filtered[2]/clear[2]-1.f)<.025f,
        "glass transmission did not use the recorded one-metre path and Beer absorption");

    auto authored=std::make_shared<NativeSolidPage>(*page);
    for(uint32_t z=0;z<8;++z)for(uint32_t y=2;y<=3;++y)for(uint32_t x=0;x<8;++x) {
        auto& pane=cell(*authored,x,y,z);
        pane.rgba=64u<<24;
        pane.normal|=255u<<24;
        pane.shadingNormal|=255u<<24;
        pane.surface|=NativeSolidCell::AuthoredTransmission<<24;
    }
    scene.solids.back().pages.front()=std::move(authored);
    scene.geometry.clear();
    scene.draws.clear();
    ++scene.revision;
    view.layer=NativeVoxelLayer::Combined;
    renderer.resetHistory();
    const auto background=renderer.render(ground(),view);
    renderer.resetHistory();
    const auto covered=renderer.render(scene,view);
    const auto visible=centre(background),tinted=centre(covered);
    check(visible[0]>.02f&&std::abs(tinted[0]/visible[0]-191.f/255.f)<.04f,
        "authored black transmission did not darken only the alpha-covered part of the pixel");
    check(background.depth==covered.depth&&background.motion==covered.motion,
        "authored glass changed the opaque depth or motion outputs");

    auto clearSheet=std::make_shared<NativeSolidPage>(*scene.solids.back().pages.front());
    for(auto& pane:clearSheet->cells)
        if((pane.surface>>24)&NativeSolidCell::AuthoredTransmission)pane.rgba|=0x00ffffffu;
    scene.solids.back().pages.front()=std::move(clearSheet);
    ++scene.revision;
    renderer.resetHistory();
    const auto throughSheet=centre(renderer.render(scene,view));
    const float expected=(191.f+64.f*.96f*.96f)/255.f;
    check(std::abs(throughSheet[0]/visible[0]-expected)<.012f,
        "thin clear glass lost the background or its two Fresnel interfaces");
}

void offscreenReflection(NativeVoxelRenderer& renderer) {
    auto scene=ground(255);
    auto view=nativePerspectiveView({4.25f,4,.25f},{4.25f,1,4.25f},.28f,1.f,.10f,80.f);
    view.layer=NativeVoxelLayer::Specular;
    view.sunDirection={0,.6f,-.8f};
    view.sunlight={8,8,8};
    const auto original=renderer.render(scene,view);
    auto color=std::make_shared<NativeSolidPage>();
    for(uint32_t y=2;y<4;++y)cell(*color,4,y,6)=surface(0x0000ffu,255,129u<<16,130,NativeSolidCell::Occupied);
    scene.solids.push_back(solid("offscreen-red",color));
    ++scene.revision;
    auto reflected=renderer.render(scene,view);
    auto id=std::find(reflected.objects.begin(),reflected.objects.end(),"offscreen-red");
    check(id!=reflected.objects.end(),"offscreen reflector was not published");
    check(std::find(reflected.objectIds.begin(),reflected.objectIds.end(),uint32_t(id-reflected.objects.begin()))==reflected.objectIds.end(),
        "reflection fixture's source must lie outside the camera view");
    const auto before=centre(original),after=centre(reflected);
    check(after[0]>before[0]+.1f&&after[1]<after[0]*.25f,"offscreen geometry did not appear in the mirror");

    auto lamp=std::make_shared<NativeSolidPage>(*color);
    for(uint32_t y=2;y<4;++y) {
        auto& value=cell(*lamp,4,y,6);
        value.rgba=0xff000000u;
    }
    scene.solids.back().pages.front()=lamp;
    ++scene.revision;
    const auto dark=centre(renderer.render(scene,view));
    auto emitting=std::make_shared<NativeSolidPage>(*lamp);
    for(uint32_t y=2;y<4;++y)cell(*emitting,4,y,6).emission=packedLamp;
    scene.solids.back().pages.front()=emitting;
    ++scene.revision;
    const auto bounce=centre(renderer.render(scene,view));
    check(bounce[0]>dark[0]+.5f&&(bounce[1]-dark[1])<(bounce[0]-dark[0])*.15f,
        "offscreen solid reflection lost emitted radiance");
}

void solidEmission(NativeVoxelRenderer& renderer) {
    auto unlit=ground();
    auto authored=unlit;
    auto litPage=std::make_shared<NativeSolidPage>(*authored.solids.front().pages.front());
    cell(*litPage,4,0,4).emission=packedLamp;
    authored.solids.front().pages.front()=std::move(litPage);
    ++authored.revision;
    auto start=nativePerspectiveView({4.1f,8,4.25f},{4.1f,1,4.25f},{0,0,-1},.6f,1.f,.1f,80.f);
    auto next=nativePerspectiveView({4.25f,8,4.25f},{4.25f,1,4.25f},{0,0,-1},.6f,1.f,.1f,80.f);
    start.sunlight=next.sunlight={};
    const auto captureMotion=[&](const NativeVoxelScene& scene) {
        renderer.resetHistory();
        renderer.render(scene,start);
        return renderer.render(scene,next);
    };
    const auto dark=captureMotion(unlit);
    const auto lit=captureMotion(authored);
    const auto background=centre(dark),combined=centre(lit);
    const size_t pixel=extent.height/2u*extent.width+extent.width/2u;
    check(lit.motion[4*pixel+3]>.5f&&std::abs(lit.motion[4*pixel])>.01f,
        "emission fixture did not measure active motion");
    check(lit.depth==dark.depth&&lit.objectIds==dark.objectIds&&lit.motion==dark.motion,
        "editing solid emission changed depth, object identity, or motion");
    for(size_t i=0;i<lampRadiance.size();++i)
        check(std::abs(combined[i]-background[i]-lampRadiance[i])<.025f,
            "solid emission was omitted, clamped, or counted twice in the combined pass");

    next.layer=NativeVoxelLayer::Emissive;
    const auto pass=renderer.render(authored,next);
    const auto emission=centre(pass);
    for(size_t i=0;i<lampRadiance.size();++i)
        check(std::abs(emission[i]-lampRadiance[i])<.005f,"emissive diagnostic lost linear HDR radiance");
    check(pass.rgba[4*(pixel+16)]==0.f,"emission leaked to the neighbouring voxel");
}

void specularFootprint(NativeVoxelRenderer& renderer) {
    auto scene=ground(255);
    auto view=nativePerspectiveView({4,8,4},{4,1,4},{0,0,-1},.6f,1.f,.10f,80.f);
    view.layer=NativeVoxelLayer::RoughnessMetallic;
    const auto flat=renderer.render(scene,view);
    auto normalCells=std::make_shared<NativeSolidPage>(*scene.solids.front().pages.front());
    for(uint32_t z=0;z<8;++z)for(uint32_t x=4;x<8;++x)
        cell(*normalCells,x,0,z).shadingNormal=55u|(114u<<8);
    scene.solids.front().pages.front()=normalCells;
    ++scene.revision;
    const auto filtered=renderer.render(scene,view);
    const size_t middle=(extent.height/2u)*extent.width+extent.width/2u;
    const auto roughness=[&](size_t pixel){return filtered.rgba[pixel*4u];};
    check(roughness(middle)>.20f&&std::abs(roughness(middle+8u)-16.f/255.f)<.002f,
        "normal variation did not broaden the local specular lobe while retaining the smooth interior");
    check(flat.depth==filtered.depth&&flat.objectIds==filtered.objectIds,
        "specular anti-aliasing changed geometric depth or object identity");

    const auto sampleNormal=[&](float x) {
        auto moving=nativePerspectiveView({x,8,4},{x,1,4},{0,0,-1},.6f,1.f,.10f,80.f);
        moving.layer=NativeVoxelLayer::SurfaceNormal;
        return centre(renderer.render(scene,moving))[0];
    };
    const auto left=sampleNormal(3.98f),right=sampleNormal(4.02f);
    check(left>.55f&&right<.69f&&std::abs(left-right)<.035f,
        "shading normal jumped as a camera crossed the cell boundary");

    auto matte=std::make_shared<NativeSolidPage>(*normalCells);
    for(auto& value:matte->cells)value.surface=(value.surface&~255u)|190u;
    scene.solids.front().pages.front()=std::move(matte);
    ++scene.revision;
    const auto normalAtDistance=[&](float height) {
        auto moving=nativePerspectiveView({3.98f,height,4},{3.98f,1,4},{0,0,-1},.6f,1.f,.1f,80.f);
        moving.layer=NativeVoxelLayer::SurfaceNormal;
        return centre(renderer.render(scene,moving))[0];
    };
    check(std::abs(normalAtDistance(50.95f)-normalAtDistance(51.05f))<.02f,
        "matte normal jumped across the projected voxel filter threshold");

    auto mixedMaterial=std::make_shared<NativeSolidPage>(*normalCells);
    for(uint32_t z=0;z<8;++z)for(uint32_t x=4;x<8;++x)
        cell(*mixedMaterial,x,0,z).surface&=~(255u<<8);
    scene.solids.front().pages.front()=mixedMaterial;
    ++scene.revision;
    check(sampleNormal(3.98f)<.51f&&sampleNormal(4.02f)>.69f,
        "glossy interpolation crossed a material boundary");
}

void projectedSkinContinuity(NativeVoxelRenderer& renderer) {
    constexpr uint32_t up=127u<<8,zeroSpecular=255u<<24;
    constexpr uint32_t state=NativeSolidCell::Occupied|NativeSolidCell::Contour|NativeSolidCell::Thin;
    auto skin=std::make_shared<NativeSolidPage>();
    for(uint32_t z=0;z<8;++z)for(uint32_t x=0;x<8;++x) {
        auto& value=cell(*skin,x,0,z);
        value=surface(0xaaaaaau,255,up,190,state);
        value.shadingNormal|=zeroSpecular;
    }
    NativeVoxelScene scene;
    scene.solids.push_back(solid("projected skin",skin));
    scene.solids.front().dimensions={24,1,24};
    scene.solids.front().pages.assign(9,skin);
    auto sample=std::make_shared<NativeSolidPage>(*skin);
    auto& centerCell=cell(*sample,4,0,4);
    centerCell.shadingNormal=55u|(114u<<8)|zeroSpecular;
    scene.solids.front().pages[4]=sample;
    auto view=nativePerspectiveView({12.5f,155.f,12.5f},{12.5f,.5f,12.5f},{0,0,-1},.75f,1.f,.1f,400.f);
    view.sunDirection={0,1,0};
    view.sunlight={6,6,6};
    view.layer=NativeVoxelLayer::SurfaceNormal;
    renderer.resetHistory();
    const auto reconstructed=renderer.render(scene,view);
    check(centre(reconstructed)[0]>.51f&&centre(reconstructed)[0]<.64f,
        "subpixel shading jump was not reconstructed from adjacent hits");

    view.layer=NativeVoxelLayer::BaseColor;
    renderer.resetHistory();
    const auto referenceHit=renderer.render(scene,view);
    check(reconstructed.depth==referenceHit.depth&&reconstructed.objectIds==referenceHit.objectIds&&
        reconstructed.motion==referenceHit.motion,"projected shading changed the receiver geometry outputs");

    auto creased=std::make_shared<NativeSolidPage>(*skin);
    auto& crease=cell(*creased,4,0,4);
    crease.normal=90u|(90u<<8);
    crease.shadingNormal=crease.normal|zeroSpecular;
    scene.solids.front().pages[4]=creased;
    ++scene.revision;
    view.layer=NativeVoxelLayer::SurfaceNormal;
    check(centre(renderer.render(scene,view))[0]>.82f,"projected normal reconstruction crossed a hard crease");

    auto painted=std::make_shared<NativeSolidPage>(*skin);
    cell(*painted,4,0,4).rgba=0xff8d8d8du;
    auto plain=scene;
    plain.solids.front().pages[4]=skin;
    scene.solids.front().pages[4]=painted;
    ++scene.revision;
    view.layer=NativeVoxelLayer::BaseColor;
    const float sourceRatio=centre(renderer.render(scene,view))[0]/centre(renderer.render(plain,view))[0];
    view.layer=NativeVoxelLayer::Direct;
    const auto plainLight=centre(renderer.render(plain,view));
    const auto paintLight=centre(renderer.render(scene,view));
    check(sourceRatio<.78f&&plainLight[0]>.2f&&paintLight[0]/plainLight[0]>sourceRatio+.05f&&
        paintLight[0]/plainLight[0]<.98f,"matte paint smoothing lost the raw color or isolated contrast");
}

void probeSchedule(NativeVoxelRenderer& renderer,NativeVoxelView view) {
    auto scene=ground();
    view.layer=NativeVoxelLayer::Indirect;
    auto image=renderer.render(scene,view);
    check(image.solidProbeRefreshed==48&&image.solidProbePending>0,"first light probe refresh was not bounded");
    for(uint32_t i=0;i<6;++i)image=renderer.render(scene,view);
    check(image.solidProbeRefreshed==0&&image.solidProbePending==0,"stable probe field did not become reusable");
    check(image.residentPageBytes>=image.solidPoolBytes&&image.pageBudgetBytes!=0&&
          image.geometryUploadBudgetBytes>0&&!image.uploadThrottled,
          "reference frame page accounting or deadline isolation failed");
    const auto radiance=centre(image);
    check(std::isfinite(radiance[0])&&radiance[0]>.02f,"indirect diagnostic is empty");
    scene.solids.push_back(blocker());
    ++scene.revision;
    image=renderer.render(scene,view);
    check(image.solidProbeRefreshed>0&&image.solidProbeRefreshed<=48,"edited geometry did not schedule nearby probes");
    scene.solids.pop_back();
    ++scene.revision;
    view.sunlight={};
    view.skyLight={.00001f,.00001f,.00001f};
    view.moonDirection={0,1,0};
    view.moonlight={.0001f,.0001f,.0001f};
    for(int i=0;i<7;++i)image=renderer.render(scene,view);
    check(!image.solidProbePending&&!image.solidProbeRefreshed,"night probe cache did not settle");
    const auto dark=image;
    for(float& channel:view.skyLight)channel*=2.f;
    const auto brighter=renderer.render(scene,view);
    check(!brighter.solidProbeRefreshed&&!brighter.solidProbePending&&centre(brighter)[0]>centre(dark)[0],
        "cached transport did not respond immediately to an irradiance change");
    for(int i=0;i<6;++i) {
        for(float& channel:view.moonlight)channel*=1.04f;
        image=renderer.render(scene,view);
        check(image.solidProbeRefreshed==0&&image.solidProbePending==0&&
              image.solidUploadBytes==0&&image.depth==dark.depth&&image.objectIds==dark.objectIds,
              "lunar intensity change retraced transport or changed geometry");
    }
    for(int i=0;i<7;++i)image=renderer.render(scene,view);
    check(!image.solidProbeRefreshed&&!image.solidProbePending,"deferred probes did not settle");

    // An overhead emitter lies behind the eye. It can only be seen by
    // the receiver through indirect transport, never via a primary hit.
    view.moonlight={};
    view.skyLight={};
    auto panel=std::make_shared<NativeSolidPage>();
    for(unsigned x=0;x<8;++x)for(unsigned z=0;z<8;++z) {
        auto& lamp=cell(*panel,x,0,z);
        lamp=surface(0x202020u,255,129u<<8,170,NativeSolidCell::Occupied);
        lamp.emission=packedLamp;
    }
    scene.solids.push_back(solid("ceiling",panel));
    scene.solids.back().pose[13]=9.f;
    ++scene.revision;
    for(int i=0;i<7;++i)image=renderer.render(scene,view);
    const auto reflected=centre(image);
    check(reflected[0]>.001f&&reflected[0]>reflected[1]*4.f&&image.depth==dark.depth,
          "voxel probes lost HDR emission behind the observer");
}

void subpixelEdgeCoverage(NativeVoxelRenderer& renderer) {
    if(const char* value=std::getenv("VSGRAYSIM_NATIVE_SOLID_EDGE_COVERAGE");value&&std::string_view(value)=="0")return;
    NativeVoxelScene scene;
    auto page=std::make_shared<NativeSolidPage>();
    for(uint32_t x=2;x<6;++x)
        cell(*page,x,3,3)=surface(0x2020e0u,255,127u<<8,127,NativeSolidCell::Occupied);
    scene.solids.push_back(solid("oblique edge witness",page));
    auto view=nativePerspectiveView({8.3f,7.2f,13.7f},{3.5f,3.5f,3.5f},.68f,1.f,.1f,80.f);
    // Material diagnostics and the base-color edge pass use the same
    // centre-ray attachments and neither uses temporal accumulation.
    view.layer=NativeVoxelLayer::RoughnessMetallic;
    renderer.resetHistory();
    const auto centre=renderer.render(scene,view);
    view.layer=NativeVoxelLayer::BaseColor;
    renderer.resetHistory();
    const auto edge=renderer.render(scene,view);
    check(centre.depth==edge.depth&&centre.objectIds==edge.objectIds&&centre.motion==edge.motion,
        "subpixel target coverage changed centre-ray depth, identity or motion");
    size_t covered=0,fractional=0;
    float fullRed=0;
    for(size_t pixel=0;pixel<edge.objectIds.size();++pixel)if(edge.objectIds[pixel]) {
        fullRed=std::max(fullRed,edge.rgba[pixel*4]);
        ++covered;
    }
    for(size_t pixel=0;pixel<edge.objectIds.size();++pixel)if(!edge.objectIds[pixel]) {
        const float red=edge.rgba[pixel*4];
        fractional+=red>.01f&&red<.99f*fullRed;
    }
    check(covered>10&&fractional>0,"oblique voxel edge lost fractional coverage on its centre-background side");
}

void movingLampBounce() {
    NativeVoxelLighting lighting;
    NativeVoxelScene scene;
    auto page=std::make_shared<NativeGeometryPage>();
    for(const auto p:std::array<NativeVec3,4>{{{-12,0,-12},{12,0,-12},{12,0,12},{-12,0,12}}})
        page->vertices.push_back({p,{0,1,0},{0,0}});
    page->indices={0,2,1,0,3,2};
    page->sphere=nativePageSphere(*page);
    scene.geometry.push_back(page);
    auto& draw=scene.draws.emplace_back();
    draw.geometry=0;
    draw.object="diffuse-floor";
    NativeVoxelView view;
    view.eye={.5f,3,.5f};view.sunlight={};view.skyLight={};
    const auto energy=[&] {
        for(int n=0;n<8;++n)lighting.update(scene,view);
        return lighting.draws()[0].diffuse[3][0];
    };
    view.sunDirection={0,1,0};
    check(energy()==0.f,"unlit floor added energy");
    // Vary the two incident spectra with fixed geometry and fixed sun axis.
    // A cache of baked colours has to retrace or returns stale irradiance.
    const auto transfer=lighting.draws()[0].transport[3];
    check(transfer[0]&&transfer[1]&&transfer[2]&&transfer[3],"missing directional transport on a floor");
    view.sunlight={3,0,0};
    view.skyLight={0,.5f,0};
    lighting.update(scene,view);
    const auto daylight=lighting.draws()[0];
    check(!lighting.stats().refreshedProbes&&daylight.diffuse[3][0]>0.f&&daylight.diffuse[3][1]>0.f&&
        daylight.diffuse[3][2]==0.f,"weather change failed to relight cached probes");
    view.sunlight={.75f,0,0};
    view.skyLight={0,1,0};
    lighting.update(scene,view);
    const auto& cloud=lighting.draws()[0];
    check(!lighting.stats().refreshedProbes&&transfer==cloud.transport[3]&&
        std::abs(cloud.diffuse[3][0]-.25f*daylight.diffuse[3][0])<1.e-5f&&
        std::abs(cloud.diffuse[3][1]-2.f*daylight.diffuse[3][1])<1.e-5f&&
        std::abs(cloud.reflection[3][1]-2.f*daylight.reflection[3][1])<1.e-5f,
        "sky and solar transfer were mixed, stale or retraced");
    view.sunlight={};
    view.skyLight={};
    view.pointLights.push_back({{0,3,0},{40,0,0},.1f,20.f});
    const float lit=energy();
    check(lit>0.f&&lighting.draws()[0].diffuse[3][1]==0.f,"lamp not coupled to bounce field");
    lighting.selectView(123);
    view.eye[0]+=.1f;
    lighting.update(scene,view);
    check(lighting.stats().sharedProbes>0,"compatible cameras repeated probe transport");
    NativeVoxelLighting isolated;
    for(int n=0;n<8;++n)isolated.update(scene,view);
    const float otherLit=isolated.draws()[0].diffuse[3][0];
    check(std::abs(energy()-otherLit)<1.e-5f,"shared incident light changed");
    view.pointLights[0].intensity[0]=20.f;
    lighting.update(scene,view);
    check(lighting.stats().sharedProbes==0,"stale light copied from another camera");
    check(std::abs(energy()-.5f*otherLit)<1.e-5f,"lamp bounce must scale in linear space");
    view.pointLights[0].position[0]=500.f;
    check(energy()==0.f,"moving light left stale indirect radiance");
    view.pointLights.clear();
    lighting.update(scene,view);
    check(lighting.stats().refreshedProbes==0,"distant light flushed receiver cache");
    scene.textures.push_back(publishNativeTexturePage({1,1,{255,0,0,255},NativeTextureEncoding::Linear}));
    draw.emissiveTexture=0;
    check(energy()>.001f,"authored emissive page lost its indirect light");
    draw.terrain=true;
    draw.groundMaterialDetail=5;
    check(energy()==0.f,"terrain detail atlas leaked daylight into unlit reflection probes");
    draw.groundMaterialDetail=0;
    check(energy()>.001f,"changing slot semantics did not invalidate probe lighting");
}

void streamedLightingPages() {
    NativeVoxelLighting lighting;
    NativeVoxelScene scene;
    NativeVoxelView view;
    auto page=std::make_shared<NativeGeometryPage>();
    page->vertices={{{0,0,0},{0,1,0},{0,0}},{{1,0,0},{0,1,0},{1,0}},{{0,0,1},{0,1,0},{0,1}}};
    for(unsigned i=0;i<4100;++i)page->indices.insert(page->indices.end(),{0,2,1});
    page->sphere=nativePageSphere(*page);
    scene.geometry.push_back(page);
    auto& draw=scene.draws.emplace_back();
    draw.object="streamed-ground";
    draw.geometry=0;
    lighting.update(scene,view);
    check(lighting.stats().pendingGeometry==1&&lighting.stats().builtGeometry==0,
        "large CPU lighting page blocked the first draw");
    lighting.reset();
    auto edit=std::make_shared<NativeGeometryPage>(*page);
    edit->vertices[1].position[0]=2.f;
    edit->sphere=nativePageSphere(*edit);
    scene.geometry[0]=edit;
    lighting.update(scene,view);
    check(lighting.stats().pendingGeometry==1&&lighting.stats().residentGeometry==0,
        "stale lighting structure survived a page edit");
    for(unsigned i=0;i<1000&&lighting.stats().pendingGeometry;++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        lighting.update(scene,view);
    }
    check(lighting.stats().residentGeometry==1&&!lighting.stats().pendingGeometry,
        "background geometry never reached the lighting cache");
    draw.pose[12]=1.f;
    lighting.update(scene,view);
    check(lighting.stats().builtGeometry==0&&lighting.stats().refittedInstanceTree==1,
        "pure movement rebuilt the page BVH");
}

void displayReadback(NativeVoxelRenderer& renderer,NativeVoxelView view) {
    const auto scene=ground();
    view.layer=NativeVoxelLayer::Direct;
    NativeVoxelFrame color;
    color.extent={1,1};
    color.rgba={1.f,.4f,.1f,1.f};
    auto rgb=nativeSrgbPreview(color,1.f);
    check(rgb[0]==255&&std::abs(int(rgb[1])-190)<=1&&std::abs(int(rgb[2])-128)<=1,
        "CPU preview lost the chromaticity of a saturated HDR highlight");
    view.exposure=.63f;
    const auto diagnostic=renderer.render(scene,view);
    const auto expected=nativeSrgbPreview(diagnostic,view.exposure);
    const auto display=renderer.render(scene,view,NativeVoxelReadback::DisplayRgba8);
    const size_t pixels=size_t(extent.width)*extent.height;
    check(display.gpuDisplayConversion&&display.displayRgba.size()==4*pixels&&display.hostReadbackBytes==4*pixels,
        "display path did not read back one packed color per pixel");
    check(display.rgba.empty()&&display.depth.empty()&&display.objectIds.empty()&&display.motion.empty(),
        "display path read diagnostic attachments");
    for(size_t i=0;i<pixels;++i) {
        for(size_t channel=0;channel<3;++channel)
            check(std::abs(int(expected[3*i+channel])-int(display.displayRgba[4*i+channel]))<=1,
                "GPU display conversion diverged from the linear diagnostic");
        check(display.displayRgba[4*i+3]==255u,"display alpha is not opaque");
    }
    const auto next=renderer.render(scene,view);
    check(next.depth==diagnostic.depth&&next.objectIds==diagnostic.objectIds&&next.rgba==diagnostic.rgba,
        "alternating display and diagnostic readback changed the render");
}
}

int main() try {
    movingLampBounce();
    streamedLightingPages();
    diagonalTerrainShadow();
    terrainShadowDemand();
    std::unique_ptr<NativeVoxelRenderer> renderer;
    try {
        renderer=std::make_unique<NativeVoxelRenderer>(extent);
    } catch(const std::exception& e) {
        const std::string_view message=e.what();
        if(message.find("no Vulkan 1.2 graphics/compute adapter")!=message.npos||
            message.find("create voxel Vulkan instance (VkResult -9)")!=message.npos) {
            std::cout<<message<<'\n';
            return 77;
        }
        throw;
    }
    const auto view=nativePerspectiveView({4.25f,8,4.25f},{4.25f,1,4.25f},{0,0,-1},.6f,1.f,.10f,80.f);
    tileLights(view);
    shadows(*renderer,view);
    voxelAtlasShadow(*renderer,view);
    geometricTerminator(*renderer,view);
    absorption(*renderer,view);
    offscreenReflection(*renderer);
    solidEmission(*renderer);
    dielectricSpecularStrength(*renderer,view);
    roughEnvironmentResponse(*renderer);
    specularFootprint(*renderer);
    projectedSkinContinuity(*renderer);
    probeSchedule(*renderer,view);
    subpixelEdgeCoverage(*renderer);
    displayReadback(*renderer,view);
    std::cout<<"Verified solid and clipped shadows, geometric light falloff, solid HDR emission, specular filtering, offscreen reflection, glass absorption, and bounded dirty radiance probes on "
        <<renderer->deviceName()<<'\n';
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
