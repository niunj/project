#include <vsgraysim/render/NativeMountedLight.h>
#include <vsgraysim/render/NativeEarth.h>
#include <vsgraysim/render/NativeEarthLayerQueue.h>
#include <vsgraysim/render/NativeVoxelQuery.h>
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include "../lib/rendering/NativeSolidInstanceHierarchy.h"
#include <vsgraysim/scene_runtime/NativeContentKey.h>
#include <vsgraysim/scene_runtime/NativeEarthColumns.h>
#include "../lib/rendering/NativeBrickBounds.h"
#include "../lib/rendering/NativeTerrainBuild.h"
#include "../lib/rendering/NativeTerrainResidency.h"
#include "../lib/rendering/NativeTerrainTexturePool.h"

#include <algorithm>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace vsgraysim::render;

void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool close(float a,float b,float tolerance=1.e-5f) {
    return std::abs(a-b)<tolerance;
}

void publishedTextureIdentity() {
    const NativeTexturePage pixels{1,1,{21,34,55,255}};
    const auto published=publishNativeTexturePage(pixels);
    require(detail::textureKey(published)==detail::textureKey(pixels),
        "published and legacy textures must address the same GPU page");
    auto copy=std::make_shared<NativeTexturePage>(*published);
    copy->rgba[0]++;
    require(detail::textureKey(copy)!=detail::textureKey(published),
        "editing a copied texture must change its content identity");
    const std::shared_ptr<const NativeTexturePage> alias(published,copy.get());
    require(detail::textureKey(alias)==detail::textureKey(copy),
        "an aliased texture must not use another page's identity");
}

void hierarchyTopology() {
    detail::NativeSolidInstanceHierarchy hierarchy;
    std::array<detail::NativeSolidWorldBounds,19> bounds;
    for(size_t index=0;index<bounds.size();++index) {
        const auto x=float(index*2);
        bounds[index]={{x,-1,-2},{x+1,1,2}};
    }
    const auto original=hierarchy.refit(bounds);
    require(original.size()==2*bounds.size()-1&&original.front().escape==original.size(),
        "solid instance hierarchy does not cover its entire node stream");
    std::vector<uint32_t> escapes;
    uint32_t next=0;
    for(size_t index=0;index<original.size();++index) {
        const auto& node=original[index];
        require(node.escape>index&&node.escape<=original.size(),"invalid instance subtree escape link");
        escapes.push_back(node.escape);
        if(node.instance==UINT32_MAX)continue;
        require(node.instance==next&&node.low==bounds[next].low&&node.high==bounds[next].high,
            "solid instance hierarchy reordered an instance");
        ++next;
    }
    require(next==bounds.size(),"solid instance hierarchy lost an instance");
    bounds.back()={{74,-4,-3},{76,6,5}};
    const auto moved=hierarchy.refit(bounds);
    require(moved.front().low==NativeVec3{0,-4,-3}&&moved.front().high==NativeVec3{76,6,5},
        "refit did not publish the moved instance's conservative bound");
    for(size_t index=0;index<moved.size();++index)
        require(moved[index].escape==escapes[index],"instance motion changed the hierarchy topology");
    bounds.front()={{-6371000.f,-.01f,1.f},{-6370999.5f,.01f,1.f}};
    const auto exact=hierarchy.refit(bounds);
    const auto data=hierarchy.pack(bounds);
    require(data.size()==8+4*exact.size()&&data[3]==exact.size(),"compressed hierarchy extent");
    for(size_t i=0;i<exact.size();++i) {
        const auto link=data[11+4*i];
        require(link==(exact[i].instance==UINT32_MAX?(0x80000000u|exact[i].escape):exact[i].instance),
                "compressed hierarchy link");
        for(size_t a=0;a<3;++a) {
            const auto q=data[8+4*i+a];
            float root=std::bit_cast<float>(data[a]),step=std::bit_cast<float>(data[a+4]);
            const float guard=4.768372e-7f*(std::abs(root)+65536.f*step);
            require(root+float(q&65535)*step-guard<=exact[i].low[a]&&
                root+float(q>>16)*step+guard>=exact[i].high[a],"compressed hierarchy clipped a boundary");
        }
    }
}

constexpr uint32_t blue=0xffee9528,orange=0xff2478e9;
NativeSolidCell authored(uint32_t rgba) {
    return {rgba,0,NativeSolidCell::Occupied<<24|0x00ff0060};
}

NativeVoxelScene structure() {
    NativeVoxelScene scene;
    auto& solid=scene.solids.emplace_back();
    solid.object="layered-structure";
    solid.cellSize=.5f;
    solid.dimensions={8,8,8};
    auto page=std::make_shared<NativeSolidPage>();
    const auto edge=NativeSolidPage::edge;
    for (size_t z=0;z<edge;++z) for (size_t y=0;y<edge;++y) for (size_t x=0;x<edge;++x) {
        const auto wall=x==0 || x==edge-1 || y==0 || y==edge-1 || z==0 || z==edge-1;
        // Interior partition stops half way up, leaving a known upper cavity.
        bool partition=y<edge/2 && (z==edge/2||z==edge/2-1);
        if (wall||partition) page->cells[(z*edge+y)*edge+x]=authored(wall?blue:orange);
    }
    solid.pages.push_back(std::move(page));
    return scene;
}

NativeVoxelScene boundedSurfaces() {
    NativeVoxelScene scene;
    auto& instance=scene.solids.emplace_back();
    instance.object="thin-layer-fixture";
    instance.dimensions={1,1,1};
    instance.cellSize=1.f;
    constexpr uint32_t state=(NativeSolidCell::Occupied|NativeSolidCell::Contour|NativeSolidCell::Thin)<<24;
    constexpr uint32_t normalZ=127u<<16;
    auto page=std::make_shared<NativeSolidPage>();
    page->cells[0]={blue,normalZ,state|0x00ff0060u,.2f,normalZ};
    // Put the second sheet in a different pool chunk to exercise address
    // remapping. Column 3 is covered by both, column 4 remains empty.
    constexpr auto alternate=2*NativeSolidPage::cellCount;
    page->displayCells.resize(alternate+2);
    page->displayCells[0]=std::bit_cast<NativeSolidCell>(NativeSolidDisplayPatch{
        {0x0f0f0f0f,0x0f0f0f0f},0xffff0000,0,alternate,2u|4u});
    page->displayCells[alternate]={orange,normalZ,state|0x00ff0060u,-.15f,normalZ};
    page->displayCells[alternate+1]=std::bit_cast<NativeSolidCell>(NativeSolidDisplayPatch{
        {0xe8e8e8e8,0xe8e8e8e8},0xffff0000,0,0,2});
    instance.pages.push_back(page);
    return scene;
}

void writeLegacyFixture(const std::filesystem::path& path,const NativeVoxelScene& scene,bool storm) {
    std::ofstream file(path,std::ios::binary);
    const auto write=[&](const auto& value) {
        file.write(reinterpret_cast<const char*>(&value),sizeof(value));
    };
    const std::string_view version=storm?"VXDRAW07":"VXDRAW06";
    file.write(version.data(),std::streamsize(version.size()));
    write(scene.revision);
    write(scene.contentRevision);
    write(scene.tick);
    write(scene.timeSeconds);
    write(scene.anchor);
    const auto& weather=scene.weather;
    write(weather.utcDate);
    write(weather.utcHours);
    write(std::array{weather.cloudCover,weather.rainMmHour,weather.snowMmHour,weather.humidity,
        weather.windSpeedMps,weather.windAzimuthDegrees,weather.visibilityM,weather.cloudBaseM,weather.cloudTopM,
        weather.surfaceWetness,weather.snowCover,weather.fogHeightM,weather.overcast});
    if(storm)write(weather.lightningActivity);
    // No ocean, geometry, textures, draw records, or ocean disturbances.
    write(std::array<uint32_t,5>{});
    write(uint32_t(1));
    const auto& solid=scene.solids.front();
    write(uint32_t(solid.object.size()));
    file.write(solid.object.data(),std::streamsize(solid.object.size()));
    write(solid.origin);
    write(solid.dimensions);
    write(solid.cellSize);
    write(solid.pose);
    write(uint32_t(0));
    write(uint32_t(1));
    write(uint8_t(1));
    for(const auto& cell:solid.pages.front()->cells) {
        write(cell.rgba);
        write(cell.normal);
        write(cell.surface);
        write(cell.plane);
        write(cell.shadingNormal);
    }
    require(bool(file),"could not write legacy solid archive fixture");
}

void emissionArchive() {
    auto scene=structure();
    auto page=std::make_shared<NativeSolidPage>(*scene.solids.front().pages.front());
    auto& lamp=page->cells.front();
    lamp.emission=256u|(16u<<9)|(8u<<18)|(18u<<27);
    lamp.shadingNormal=127u;
    scene.solids.front().pages.front()=page;
    scene.weather.lightningActivity=.5f;
    const auto name="native-solid-emission-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto path=std::filesystem::temp_directory_path()/name;
    struct RemoveFixture {
        std::filesystem::path path;
        ~RemoveFixture(){std::error_code error;std::filesystem::remove(path,error);}
    } fixture{path};
    const NativeVoxelQueryRay ray{{-2.f,.25f,.25f},{1,0,0}};

    writeNativeVoxelScene(path,scene);
    const auto restored=readNativeVoxelScene(path);
    require(restored.solids.front().pages.front()->cells==page->cells&&
        close(restored.weather.lightningActivity,scene.weather.lightningActivity),
        "solid HDR archive roundtrip lost weather or cell attributes");
    const auto lit=nativeQuerySolid(restored,ray);
    require(lit&&lit->cell.emission==lamp.emission&&close(lit->distance,2.f),
        "CPU query lost the restored radiance or changed the voxel intersection");

    auto expected=lamp;
    expected.emission=0;
    for(const bool storm:{false,true}) {
        writeLegacyFixture(path,scene,storm);
        const auto legacy=readNativeVoxelScene(path);
        const auto hit=nativeQuerySolid(legacy,ray);
        require(hit&&hit->cell==expected&&close(hit->distance,lit->distance)&&
            close(legacy.weather.lightningActivity,storm?.5f:0.f),
            "legacy solid archive did not preserve geometry, material, or storm data");
    }

    auto layered=boundedSurfaces();
    auto pane=std::make_shared<NativeSolidPage>(*layered.solids.front().pages.front());
    const auto patch=std::bit_cast<NativeSolidDisplayPatch>(pane->displayCells.front());
    for(auto* surface:{&pane->cells.front(),&pane->displayCells[patch.firstLayer]}) {
        surface->surface|=(NativeSolidCell::Glass|NativeSolidCell::AuthoredTransmission)<<24;
        surface->normal|=224u<<24;
    }
    layered.solids.front().pages.front()=pane;
    writeNativeVoxelScene(path,layered);
    const auto restoredPane=readNativeVoxelScene(path).solids.front().pages.front();
    require(restoredPane->cells==pane->cells&&restoredPane->displayCells==pane->displayCells,
        "solid archive lost authored optical transmission from the base or a layered surface");
}

void earthLodSeam() {
    class Tiles final : public NativeEarthTileSource {
    public:
        explicit Tiles(bool equalLevel=false,uint32_t maximumLevel=1):equalLevel_(equalLevel),maximumLevel_(maximumLevel) {
            const auto make=[](float height,uint32_t sourceLevel) {
                auto tile=std::make_shared<NativeEarthTile>();
                tile->width=tile->height=97;
                tile->heights.assign(97*97,height);
                tile->elevationSourceLevel=sourceLevel;
                return tile;
            };
            coarse=make(100.f,0);
            fine=make(900.f,1);
        }
        uint32_t maxLevel() const override {return maximumLevel_;}
        bool mayRefine(NativeEarthAddress address) const override {
            return address.level<maximumLevel_&&(equalLevel_||address.x>=(1u<<address.level));
        }
        std::shared_ptr<const NativeEarthTile> resident(NativeEarthAddress address) const override {
            if(fineEvicted&&address.level)return {};
            return address.level==0||(equalLevel_&&address.x<2)?coarse:fine;
        }
        bool immutableGeneration() const override {return immutable;}
        uint64_t generation() const override {return version;}
        uint64_t version=0;
        bool immutable=false;
        bool fineEvicted=false;
    private:
        bool equalLevel_;
        uint32_t maximumLevel_;
        std::shared_ptr<NativeEarthTile> coarse,fine;
    } tiles;
    NativeEarth earth;
    NativeVoxelScene scene;
    const NativeEarthView globe{{},{0,-6378137.f,0}}; // Read the full cover from the centre.
    {
        NativeEarthLayerQueue producer(std::make_unique<Tiles>());
        NativeVoxelScene local;
        producer.begin(local,globe,{});
        local.geometry.emplace_back(std::make_shared<NativeGeometryPage>());
        const auto published=producer.publish(local);
        require(published.asyncBuild&&published.tiles==5&&local.draws.size()==5&&local.earthDemand&&
            std::all_of(local.draws.begin(),local.draws.end(),[&](const auto& d){
                return d.geometry>0&&d.geometry<local.geometry.size();
            }),"background Earth publication overwrote a foreground page");
        producer.begin(local,globe,{});
        ++local.tick;
        bool stale=false;
        try {producer.publish(local);}catch(const std::logic_error&){stale=true;}
        require(stale&&local.draws.size()==5,"stale Earth layer entered the next tick");
    }
    {
        Tiles residentBoth(true);
        NativeEarth paced;
        NativeEarthSettings budget;
        budget.activationBudget=1;
        residentBoth.fineEvicted=true;
        NativeVoxelScene first,second,third;
        require(paced.append(first,residentBoth,globe,budget).tiles==2,"initial root coverage");
        residentBoth.fineEvicted=false;
        const auto step=paced.append(second,residentBoth,globe,budget);
        require(step.tiles==5&&step.activatedTiles==4&&step.deferredSplits==1,
            "burst admission did not retain a complete sibling group and its coarse neighbour");
        const auto settled=paced.append(third,residentBoth,globe,budget);
        require(settled.tiles==8&&settled.activatedTiles==4&&!settled.deferredSplits,
            "resident children starved by activation budget");
        NativeEarth offline;
        NativeVoxelScene complete;
        require(offline.appendWhenReady(complete,residentBoth,globe,budget).tiles==8,
            "locked capture was throttled");
    }
    {
        Tiles catalog(true);
        catalog.immutable=true;
        NativeEarth revisited;
        auto select=[&](uint32_t limit) {
            NativeVoxelScene sample;
            NativeEarthSettings settings;
            settings.maxLevel=limit;
            return revisited.append(sample,catalog,globe,settings);
        };
        require(select(1).tiles==8,"missing initial sibling set");
        catalog.fineEvicted=true;
        require(select(0).tiles==2,"root-only transition failed");
        const auto restored=select(1);
        require(restored.tiles==8&&restored.historyHits==8&&!restored.requests,
                "return cut discarded immutable fine pages");
        ++catalog.version;
        const auto edited=select(1);
        require(!edited.historyHits&&edited.tiles==2&&edited.requests,"generation mixed old and new siblings");
    }
    NativeEarth forecast;
    require(!forecast.prefetch(scene,tiles,globe).requests&&scene.draws.empty()&&scene.geometry.empty(),
        "Earth forecast published into the active scene");
    tiles.fineEvicted=true;
    NativeVoxelScene destination;
    NativeEarth pending;
    const auto missing=pending.appendWhenReady(destination,tiles,globe,{});
    require(missing.requests&&destination.draws.empty()&&destination.geometry.empty()&&
            !destination.earthDemand,"partial terrain was published during a capture retry");
    NativeVoxelScene live;
    NativeEarth interactive;
    const auto fallback=interactive.append(live,tiles,globe);
    require(fallback.requests&&fallback.residentFallbacks&&fallback.tiles==2&&live.draws.size()==2,
            "live streaming left a hole while children were pending");
    require(forecast.append(destination,tiles,globe).tiles==5,"forecast lost its fine tiles before the cut");
    tiles.fineEvicted=false;
    NativeVoxelScene refined;
    require(interactive.append(refined,tiles,globe).tiles==5&&refined.draws.size()==5,
            "live streaming retained a parent over ready children");
    NativeVoxelScene ready;
    const auto settled=pending.appendWhenReady(ready,tiles,globe,{});
    require(!settled.requests&&settled.tiles==5&&ready.earthDemand&&ready.draws.size()==5,
        "completed cover did not publish all pages and the GPU mailbox");
    auto group=std::make_shared<NativeEarth::Group>();
    earth.setGroup(group);
    const auto stats=earth.append(scene,tiles,globe);
    {
        NativeEarth peer;
        peer.setGroup(group);
        auto secondView=globe;
        secondView.eye[1]+=.5f;
        NativeVoxelScene other;
        auto second=peer.append(other,tiles,secondView);
        require(second.sharedMeshes==stats.tiles&&other.geometry==scene.geometry,
            "slightly offset view rebuilt common Earth pages");
        ++tiles.version;
        NativeVoxelScene changed;
        require(!peer.append(changed,tiles,secondView).sharedMeshes,"reused Earth pages across generations");
        --tiles.version;
    }
    require(stats.tiles==5,"mixed-level Earth cover is incomplete");
    tiles.fineEvicted=true;
    NativeVoxelScene stillVisible;
    const auto retained=earth.append(stillVisible,tiles,globe);
    require(retained.tiles==stats.tiles&&retained.requests==0&&retained.reusedMeshes==stats.tiles,
        "source eviction caused an already displayed Earth cover to revert to its parent");
    tiles.fineEvicted=false;
    const auto child=std::find_if(scene.draws.begin(),scene.draws.end(),[](const auto& draw) {
        return draw.object=="earth/1/2/0";
    });
    require(child!=scene.draws.end(),"adjacent fine Earth page was not rendered");
    const auto& mesh=*scene.geometry[child->geometry];
    const auto chart=nativeEarthChart({45.,45.,0.,0.});
    const auto point=[&](uint32_t x,uint32_t y) {
        const auto& position=mesh.vertices[y*97+x].position;
        return chart.toEcef({position[0],position[1],position[2]});
    };
    const auto distance=[](const NativeEarthVector& a,const NativeEarthVector& b) {
        return std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);
    };
    const auto a=nativeEarthEcef(45.,0.,100.),b=nativeEarthEcef(90.-25.*180./96.,0.,100.);
    const NativeEarthVector midpoint{.5*(a[0]+b[0]),.5*(a[1]+b[1]),.5*(a[2]+b[2])};
    require(distance(point(0,49),midpoint)<1.,"fine Earth boundary has a crack at the coarse ECEF chord");
    require(distance(point(48,48),nativeEarthEcef(45.,45.,900.))<1.,"Earth stitch changed the interior DSM");

    Tiles sparse(false,2);
    NativeVoxelScene sparseCover;
    const auto sparseStats=earth.append(sparseCover,sparse,globe);
    require(sparseStats.tiles==17&&sparseStats.requests==0&&sparseStats.seamFallbacks>0,
        "an unrefinable neighbour blocked all finer resident terrain at a sparse catalogue edge");

    Tiles hybrid(true);
    NativeVoxelScene sameLevel;
    earth.append(sameLevel,hybrid,globe);
    const auto fine=std::find_if(sameLevel.draws.begin(),sameLevel.draws.end(),[](const auto& draw) {
        return draw.object=="earth/1/2/0";
    });
    require(fine!=sameLevel.draws.end(),"hybrid catalogue dropped its detailed tile");
    const auto& points=sameLevel.geometry[fine->geometry]->vertices;
    const auto hybridPoint=[&](uint32_t x,uint32_t y) {
        const auto& p=points[y*97+x].position;
        return chart.toEcef({p[0],p[1],p[2]});
    };
    require(distance(hybridPoint(0,48),nativeEarthEcef(45.,0.,100.))<1.,
        "an inherited low-detail DEM opened a seam at identical render LOD");
    const auto ramp=distance(hybridPoint(1,48),nativeEarthEcef(45.,90./96.,100.));
    require(ramp>1.&&ramp<100.&&distance(hybridPoint(48,48),nativeEarthEcef(45.,45.,900.))<1.,
        "DEM transition is a single-cell step or changed the interior");

    NativeEarthSettings strict;
    constexpr double edge=125000.;
    auto edges=std::make_shared<NativeEarthSettings::ChartSurface::EdgeProfiles>();
    for(auto& profile:*edges)profile.assign(2,{700.f,{0,1,0}});
    // The extra high-resolution knot lies between two coarse edge vertices.
    (*edges)[0].insert((*edges)[0].begin()+1,{950.f,{0,1,0}});
    strict.localTerrain.push_back({chart,-edge,edge,-edge,edge,-20000.,60000.,1,edges});
    NativeVoxelScene exterior;
    earth.append(exterior,tiles,globe,strict);
    const auto parent=std::find_if(exterior.draws.begin(),exterior.draws.end(),[](const auto& draw) {
        return draw.object=="earth/1/2/0";
    });
    require(parent!=exterior.draws.end(),"local terrain replacement discarded the surrounding Earth");
    size_t joined=0;
    bool highKnot=false;
    for(const auto& vertex:exterior.geometry[parent->geometry]->vertices) {
        const auto [x,y,z]=vertex.position;
        if(std::abs(x+edge)<1.&&std::abs(z)<1.&&std::abs(y-950.f)<.5f)highKnot=true;
        if((std::abs(x-edge)<1.&&std::abs(z)<=edge+1.&&std::abs(y-700.f)<.5f)||
           (std::abs(std::abs(z)-edge)<1.&&std::abs(x)<=edge+1.&&std::abs(y-700.f)<.5f))++joined;
        require(std::abs(x)>=edge-1.||std::abs(z)>=edge-1.||y<-20000.f,
            "raster backdrop reoccupied the local terrain footprint");
    }
    require(joined>6&&highKnot,"raster backdrop cut did not follow the loaded terrain boundary");
    const auto& exteriorPage=*exterior.geometry[parent->geometry];
    const auto heightAt=[&](double x,double z) {
        double result=-1.e8;
        for(size_t i=0;i<exteriorPage.indices.size();i+=3) {
            const auto a=exteriorPage.vertices[exteriorPage.indices[i]].position;
            const auto b=exteriorPage.vertices[exteriorPage.indices[i+1]].position;
            const auto c=exteriorPage.vertices[exteriorPage.indices[i+2]].position;
            const double dx=b[0]-a[0],dz=b[2]-a[2],ex=c[0]-a[0],ez=c[2]-a[2];
            const auto det=dx*ez-dz*ex;
            if(std::abs(det)<1.e-6)continue;
            const auto u=((x-a[0])*ez-(z-a[2])*ex)/det,v=(dx*(z-a[2])-dz*(x-a[0]))/det;
            if(u>=0.&&v>=0.&&u+v<=1.)result=std::max(result,a[1]+u*(b[1]-a[1])+v*(c[1]-a[1]));
        }
        return result;
    };
    for(const auto x:{-edge,edge})for(double z=-edge-50000.;z<-edge;z+=500.) {
        const auto a=heightAt(x-.2,z),b=heightAt(x+.2,z);
        require(a>-1.e7&&b>-1.e7&&std::abs(a-b)<.5,"projected TB corner has a crack in its exterior collar");
    }
}

void oceanCoverage() {
    // A small deep-LOD survey at the anchor. Other pages are unclassified
    // and must remain present even with numerically identical heights.
    class Survey final : public NativeEarthTileSource {
    public:
        static NativeEarthAddress focus(uint32_t level) {
            return NativeEarthAddress::at(25.,121.,level);
        }
        uint32_t maxLevel() const override {return 14;}
        bool mayRefine(NativeEarthAddress a) const override {
            return a.level<maxLevel()&&a==focus(a.level);
        }
        std::shared_ptr<const NativeEarthTile> resident(NativeEarthAddress a) const override {
            return a==focus(maxLevel())?measured:plain;
        }
        std::shared_ptr<NativeEarthTile> measured,plain;
    } tiles;
    tiles.plain=std::make_shared<NativeEarthTile>();
    tiles.plain->width=tiles.plain->height=9;
    tiles.plain->heights.resize(81);
    tiles.measured=std::make_shared<NativeEarthTile>(*tiles.plain);
    tiles.measured->flattenedSeaToleranceM=1.f;
    const NativeEarthView camera{{},{0,10,0}};
    NativeEarthSettings settings;
    settings.maxVisibleTiles=128;
    NativeEarth earth;
    const auto render=[&]() {
        NativeVoxelScene scene;
        scene.anchor={25.,121.,0.,0.};
        scene.ocean.emplace();
        scene.ocean->halfExtentM=10000.f;
        return earth.append(scene,tiles,camera,settings);
    };
    const auto covered=render();
    require(covered.directSeaTiles==1&&covered.tiles>0,"survey sea did not bypass the redundant raster surface");
    tiles.measured=std::make_shared<NativeEarthTile>(*tiles.measured);
    tiles.measured->heights[40]=4.f;
    ++tiles.measured->revision;
    const auto island=render();
    require(!island.directSeaTiles&&island.tiles==covered.tiles+1&&island.triangles>covered.triangles,
            "partial water coverage erased a surveyed island");
    settings.voxelColumns=true;
    const auto collect=[&] {
        NativeVoxelScene scene;
        scene.anchor={25.,121.,0.,0.};
        const auto report=earth.append(scene,tiles,camera,settings);
        require(report.columnTiles==scene.solids.size()&&report.tiles==scene.solids.size()+scene.draws.size(),
                "terrain hierarchy lost or double published a surface");
        require(report.columnBytes<=settings.columnBudgetBytes,"Earth column working set exceeded budget");
        return scene;
    };
    const auto first=collect();
    const auto again=collect();
    require(!first.solids.empty()&&first.solids.size()==again.solids.size(),"survey pages did not use direct columns");
    for(size_t i=0;i<first.solids.size();++i) {
        const auto& solid=first.solids[i];
        require(solid.terrain&&solid.pages==again.solids[i].pages,"static Earth page rebuilt");
        require(std::none_of(first.draws.begin(),first.draws.end(),[&](const auto& d){return d.object==solid.object;}),
                "Earth column submitted twice");
    }
    settings.columnBudgetBytes=0;
    const auto fallback=collect();
    require(fallback.solids.empty()&&fallback.draws.size()==first.draws.size()+first.solids.size(),
            "column eviction opened a hole in the cover");
}

NativeVoxelScene intervalBricks() {
    NativeEarthTile tile;
    tile.width=tile.height=1;
    tile.layout=NativeEarthHeightLayout::CellCenters;
    tile.occupiedStepM=.5;
    tile.columnOffsets={0,2};
    tile.occupiedRuns={{-1,0},{8,9}};
    tile.heights={9};
    const auto volume=detail::earthVolume(tile,{0,-1,0},2.f,2.f);
    require(volume&&volume->pages.size()==3&&!volume->pages[1],"empty vertical brick was allocated");
    NativeVoxelScene scene;
    scene.solids.push_back(*volume);
    scene.solids.front().object="earth/interval";
    validateNativeVoxelScene(scene);
    tile.occupiedRuns[0][1]=.2f;
    require(!detail::earthVolume(tile,{0,-1,0},2.f,2.f),"unaligned run was silently quantised");
    return scene;
}

NativeVoxelScene saddleColumns() {
    NativeEarthTile tile;
    tile.width=tile.height=2;
    tile.imagery.width=tile.imagery.height=8;
    tile.imagery.rgba.resize(8*8*4,255);
    for(size_t i=0;i<64;++i) {
        tile.imagery.rgba[i*4]=i%8<4?255:0;
        tile.imagery.rgba[i*4+1]=i/8<4?0:255;
        tile.imagery.rgba[i*4+2]=0;
    }
    constexpr std::array<NativeVec3,4> grid{{{0,0,0},{2,2,0},{0,2,2},{2,0,2}}};
    const auto terrain=detail::earthColumns(tile,grid);
    require(bool(terrain),"regular height chart rejected");
    NativeVoxelScene scene;
    scene.solids.push_back(*terrain);
    scene.solids.front().object="earth/saddle";
    validateNativeVoxelScene(scene);
    return scene;
}

NativeVoxelScene rasterFixture(uint32_t variant) {
    auto tile=std::make_shared<NativeEarthTile>();
    tile->width=tile->height=9;
    tile->revision=variant+1;
    tile->imagery.width=tile->imagery.height=64;
    tile->imagery.rgba.resize(64*64*4);
    for(size_t i=0;i<tile->imagery.rgba.size();++i)
        tile->imagery.rgba[i]=uint8_t((i*17+i/64+variant*57)%251);
    std::array<NativeVec3,81> points;
    for(size_t i=0;i<81;++i)
        points[i]={float(i%9),std::sin(float(i)*.47f)*.21f+variant*.12f,float(i/9)};
    auto original=detail::earthColumns(*tile,points);
    tile->preparedCharts=detail::prepareEarthCharts(tile);
    std::shared_ptr<const NativeEarthDemand::Grid> grid;
    auto solid=detail::earthColumns(*tile,points,&grid);
    require(grid&&original&&solid&&*solid->surfaceTexels==*original->surfaceTexels&&
        solid->pages[0]->cells==original->pages[0]->cells,"asynchronous chart changed terrain colours");
    NativeVoxelScene result;
    result.earthDemand=std::make_shared<NativeEarthDemand>();
    result.earthDemand->parameters.limits={1,16,0,0};
    result.earthDemand->parameters.centre={1.f,.5f,1.f,10.f};
    result.earthDemand->parameters.screen={1.f,0.f,800.f,2.f};
    result.earthDemand->grids.emplace(solid->surfaceTexels.get(),grid);
    result.solids.push_back(*solid);
    result.solids.front().object="earth/gpu-raster";
    return result;
}

// A synthetic 4x2 DEM cut exercises the virtual chart path independently
// of the SDK topic's baked Kaikoura bricks. Never invent geographic data.
NativeVoxelScene sharedCut(unsigned edit){
    auto scene=rasterFixture(edit);
    for(unsigned i=1;i<8;++i){
        auto tile=rasterFixture(i);
        scene.earthDemand->grids.insert(tile.earthDemand->grids.begin(),tile.earthDemand->grids.end());
        auto& solid=tile.solids.front();
        solid.object+="-"+std::to_string(i);
        solid.pose[12]=8.f*float(i%4);
        solid.pose[14]=8.f*float(i/4);
        scene.solids.push_back(std::move(solid));
    }
    auto building=structure().solids.front();
    building.pose[12]=5.f;
    building.pose[14]=6.f;
    scene.solids.push_back(std::move(building));
    scene.revision=scene.contentRevision=edit+1;
    return scene;
}

void partitionPackets(){
    using Table=detail::TerrainResidency;
    Table cold;
    cold.capacity=Table::maxPages;
    std::vector<Table::Item> items;
    NativeSolidPage page;
    uint64_t dem=0,coverage=0,bytes=0;
    for(uint32_t i=0;i<cold.capacity;++i){
        detail::ContentKey key{i+1u,0};
        cold.ids.emplace(key,i);
        items.push_back({key,0,0,nullptr,0,page.cells});
    }
    cold.models=cold.capacity;
    // Exercise out-of-order aliases including the wide directory encoding
    // and fourteen empty patch ranges. Import must not transmit cell data.
    cold.patches={{1u<<22,cold.capacity-1},{5,0},{7,cold.capacity-1}};
    const auto imported=cold.packet(items,nullptr,false,dem,coverage,true,&bytes);
    auto offsets=8+cold.capacity;
    require(imported[3]==2&&!imported[6]&&!bytes&&imported[offsets+16]==offsets+17+6,
            "wide partition packet bounds");
    require(imported[imported[offsets]]==5&&imported[imported[offsets+15]]==(1u<<22)&&
            imported[imported[offsets+15]+1]==1023,"wide alias remapping");
    const auto repeated=cold.packet({},&cold,true,dem,coverage);
    require(repeated[8]==25&&repeated[24]==repeated.size(),"unchanged partition aliases");
    // Remove the first page and compact the last request into its hole.
    // Its old ordinal must not index the unrelated first shard.
    auto shrunk=cold;
    shrunk.patches.clear();
    shrunk.ids.erase(items.front().key);
    items.erase(items.begin());
    --shrunk.models;
    shrunk.retainOrdinals(items,cold);
    const auto hot=shrunk.packet(items,&cold,false,dem,coverage,false,&bytes);
    require(shrunk.ids.at(items.back().key)==0&&!(hot[8]&0x80000000u)&&
            hot[8+1024]==0x80000000u&&bytes==sizeof(page.cells),"unsafe cross-shard hit");
}

int shardedResidency(){
    setenv("VSGRAYSIM_NO_DYNAMIC_PAGES","1",1);
    auto scene=structure();
    auto& model=scene.solids.front();
    model.dimensions={64*8,8,33*8};
    model.pages.clear();
    auto brick=[](uint32_t i){
        auto page=std::make_shared<NativeSolidPage>();
        page->cells.fill(authored(0xff000000u|((i*2654435761u)&0xffffffu)));
        return page;
    };
    constexpr uint32_t n=2049;
    for(uint32_t i=0;i<64*33;++i)
        model.pages.push_back(i<n?brick(i):model.pages[(i-n)*32]);
    auto camera=nativePerspectiveView({128,155,66},{128,0,66},{0,0,-1},1.f,1.6f,.1f,500.f);
    camera.layer=NativeVoxelLayer::BaseColor;
    camera.solidPageBudgetBytes=n*sizeof(NativeSolidPage::Cells);
    NativeVoxelRenderer gpu({256,160}),cpu({256,160});
    auto check=[&](unsigned expected){
        auto frame=gpu.render(scene,camera);
        std::cout<<"pages="<<frame.modelDevicePages<<" misses="<<frame.modelDeviceMisses
                 <<" evictions="<<frame.terrainDeviceEvicted<<" payload="<<frame.solidUploadBytes<<std::endl;
        require(frame.brickPartitions==3&&frame.modelDevicePages==n&&frame.modelDeviceMisses==expected,"partitioned allocator misses");
        require(frame.solidUploadBytes==expected*sizeof(NativeSolidPage::Cells),"unexpected model upload");
        setenv("VSGRAYSIM_CPU_MODEL_SLOTS","1",1);
        const auto ref=cpu.render(scene,camera);
        unsetenv("VSGRAYSIM_CPU_MODEL_SLOTS");
        require(!ref.modelDevicePages&&ref.solidInstances&&frame.rgba==ref.rgba&&frame.depth==ref.depth&&
                frame.motion==ref.motion&&frame.objectIds==ref.objectIds,"partition address mismatch");
        return frame.terrainDeviceEvicted;
    };
    check(n);
    check(0);
    check(0);
    std::swap(model.pages[1023],model.pages[2048]);
    ++scene.contentRevision;
    ++scene.revision;
    check(0);
    model.pages[9]=brick(n+2);
    model.pages[1025]=brick(n+3);
    model.pages[2048]=brick(n+4);
    ++scene.contentRevision;
    ++scene.revision;
    require(check(3)==3,"expected one eviction in each full partition");
    check(0);
    return 0;
}

int dynamicIpc(){
    if(std::getenv("VSGRAYSIM_NO_DYNAMIC_PAGES"))return 77;
    int pair[2];
    require(!socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,pair),"dynamic page IPC");
    setenv("VSGRAYSIM_COMPUTE_GROUP",("dynamic-"+std::to_string(getpid())).c_str(),1);
    const auto pid=fork();
    require(pid>=0,"fork dynamic test");
    const bool consumer=pid==0;
    const int fd=pair[consumer];
    ::close(pair[!consumer]);
    // Cold driver caches compile both one- and two-bank pipelines in separate processes.
    alarm(270);
    auto sendWord=[fd](uint64_t value){require(send(fd,&value,sizeof(value),MSG_NOSIGNAL)==sizeof(value),"send frame identity");};
    auto readWord=[fd](){uint64_t value=0;require(recv(fd,&value,sizeof(value),0)==sizeof(value),"missing frame identity");return value;};
    auto identity=[](const NativeVoxelFrame& frame){
        detail::ContentKey h;
        h.add(std::as_bytes(std::span(frame.rgba)));
        h.add(std::as_bytes(std::span(frame.depth)));
        h.add(std::as_bytes(std::span(frame.objectIds)));
        h.add(std::as_bytes(std::span(frame.motion)));
        return h.digest;
    };
    const auto scene=sharedCut(0);
    auto camera=nativePerspectiveView({16,30,8},{16,0,8},{0,0,-1},1.1f,1.6f,.1f,80.f);
    camera.layer=NativeVoxelLayer::BaseColor;
    NativeVoxelRenderer renderer({256,160});
    uint64_t expected=0;
    if(consumer)expected=readWord();
    if(consumer&&!expected)return 77;
    const auto first=renderer.render(scene,camera);
    std::cout<<"consumer="<<consumer<<" hash="<<identity(first)<<" bank="<<first.adoptedSolidBytes
             <<" atlas="<<first.adoptedChartBytes<<" DEM="<<first.terrainDevicePages
             <<" models="<<first.modelDevicePages<<" modelMisses="<<first.modelDeviceMisses
             <<" misses="<<first.terrainDeviceMisses<<" upload="<<first.terrainTextureUploads
             <<" slots="<<first.solidPagesResident<<" shared="<<first.sharedPageCount<<std::endl;
    if(!consumer){
        const bool supported=first.sharedPageCount&&first.terrainDeviceMapping&&first.terrainDevicePages;
        if(supported)require(first.modelDevicePages==1&&first.modelDeviceMisses==1,"cold model allocation missing");
        sendWord(supported?identity(first):0);
        if(supported){
            require(readWord()==1,"consumer aborted COW");
            const auto unchanged=renderer.render(scene,camera);
            require(unchanged.rgba==first.rgba&&unchanged.objectIds==first.objectIds&&unchanged.depth==first.depth,
                    "peer mutation leaked into original view");
        }
        int status=0;
        require(waitpid(pid,&status,0)==pid&&WIFEXITED(status),"consumer failed");
        return WEXITSTATUS(status);
    }
    require(identity(first)==expected&&first.adoptedSolidBytes&&first.adoptedChartBytes&&
        !first.terrainTextureUploads&&!first.solidUploadBytes&&!first.terrainDeviceMisses&&
        first.modelDevicePages==1&&!first.modelDeviceMisses,
        "GPU bank/atlas were not adopted intact");
    auto changed=sharedCut(9);
    renderer.enqueue(changed,camera);
    renderer.enqueue(scene,camera);
    const auto edited=renderer.collect(),restored=renderer.collect();
    std::cout<<"cow="<<edited.solidCowBytes<<" chartCow="<<edited.chartCowBytes
             <<" dirtyCharts="<<edited.terrainTextureUploads<<" dirtyDEM="<<edited.terrainDeviceMisses<<std::endl;
    require(!edited.solidBankDetaches&&edited.chartCowBytes&&!edited.solidCowBytes&&
        edited.privateBrickBytes==sizeof(NativeSolidPage::Cells)&&
        edited.terrainTextureUploads==1&&edited.terrainDeviceMisses==1&&
        edited.chartCowBytes==8*detail::NativeTerrainTexturePool::bytes&&edited.rgba!=first.rgba&&edited.depth!=first.depth,
        "private edit failed");
    require(!restored.solidBankDetaches&&!restored.chartCowBytes&&restored.rgba==first.rgba&&
        restored.depth==first.depth&&restored.objectIds==first.objectIds,"stale physical mapping after rollback");
    // Split a second reader on a model-only edit. The chart stays shared and
    // the DEM tail must not be regenerated just because a roof disappeared.
    NativeVoxelRenderer second({256,160});
    const auto original=second.render(scene,camera);
    require(original.adoptedSolidBytes&&original.adoptedChartBytes&&identity(original)==expected,
            "model editor did not start from the published version");
    auto opened=scene;
    auto& roof=opened.solids.back().pages.front();
    auto page=std::make_shared<NativeSolidPage>(*roof);
    for(size_t z=1;z<7;++z)for(size_t x=1;x<7;++x)page->cells[(z*8+7)*8+x]={};
    roof=page;
    ++opened.revision;
    ++opened.contentRevision;
    const auto damage=second.render(opened,camera);
    std::cout<<"modelUpload="<<damage.solidUploadBytes<<" retained="<<damage.solidCowBytes
             <<" modelGPU="<<damage.modelDeviceMisses<<" private="<<damage.privateBrickBytes<<" modelDEM="<<damage.terrainDeviceMisses<<" modelAtlas="<<damage.chartCowBytes<<std::endl;
    require(!damage.solidBankDetaches&&!damage.solidCowBytes&&damage.modelDeviceMisses==1&&
            damage.modelDevicePages==1&&damage.solidUploadBytes==sizeof(NativeSolidPage::Cells)&&
            !damage.chartCowBytes&&!damage.terrainTextureUploads&&!damage.terrainDeviceMisses&&
            damage.depth!=original.depth,"model-only edit dirtied terrain or failed to remove the roof");
    const auto stable=second.render(opened,camera);
    require(stable.rgba==damage.rgba&&!stable.solidUploadBytes&&!stable.modelDeviceMisses,
            "unchanged overlay uploaded twice");
    auto painted=opened;
    auto paint=std::make_shared<NativeSolidPage>(*page);
    for(auto& c:paint->cells)if(c.rgba==blue)c.rgba=orange;
    painted.solids.back().pages.front()=paint;
    ++painted.revision;
    ++painted.contentRevision;
    const auto replaced=second.render(painted,camera);
    require(replaced.modelDeviceMisses==1&&replaced.terrainDeviceEvicted==1&&
            replaced.rgba!=damage.rgba&&replaced.depth==damage.depth,"GPU did not replace private slot");
    const auto rolled=second.render(scene,camera);
    require(rolled.rgba==original.rgba&&rolled.depth==original.depth&&!rolled.solidUploadBytes&&
            !rolled.solidCowBytes,"model rollback did not reuse original slots");
    auto mixed=sharedCut(9);
    mixed.solids.back().pages.front()=paint;
    ++mixed.revision;
    ++mixed.contentRevision;
    second.resetHistory(); // compare two fresh temporal histories
    const auto combined=second.render(mixed,camera);
    require(combined.modelDeviceMisses==1&&combined.terrainDeviceMisses==1&&
            combined.privateBrickBytes==2*sizeof(NativeSolidPage::Cells)&&
            !combined.solidCowBytes,"mixed DEM and model overlay allocation failed");
    NativeVoxelRenderer reference({256,160});
    const auto full=reference.render(mixed,camera);
    auto difference=[](const auto& a,const auto& b){
        size_t count=0,first=a.size();
        double peak=0;
        for(size_t i=0;i<a.size();++i)if(a[i]!=b[i]){
            ++count;first=std::min(first,i);
            peak=std::max(peak,std::abs(double(a[i])-double(b[i])));
        }
        std::cout<<count<<"/"<<peak<<"/"<<first;
    };
    std::cout<<"mixed differences color=";difference(full.rgba,combined.rgba);
    std::cout<<" depth=";difference(full.depth,combined.depth);
    std::cout<<" id=";difference(full.objectIds,combined.objectIds);std::cout<<std::endl;
    require(full.rgba==combined.rgba&&full.depth==combined.depth&&full.objectIds==combined.objectIds,
            "layered directory differs from full rebuild");
    sendWord(1);
    return 0;
}

void terrainPageTests() {
    {
        const auto terrain=saddleColumns();
        auto cells=terrain.solids.front().pages.front()->cells;
        detail::TerrainBuildJob job{};
        require(detail::encodeTerrainBrick(cells,11,job)&&job.header==std::array<uint32_t,4>{11,1,1,1}
            &&job.columns[0][3]==cells[0].rgba,"packed terrain build input lost the source chart");
        cells[0].surface^=1;
        require(!detail::encodeTerrainBrick(cells,11,job),"custom material silently replaced by default terrain");
        cells[0].surface^=1;
        cells[2]=cells[0];
        require(!detail::encodeTerrainBrick(cells,11,job),"sparse edited row incorrectly accepted as regular");
    }
    using Pool=detail::NativeTerrainTexturePool;
    Pool pool;
    auto source=std::make_shared<std::vector<uint32_t>>(2*Pool::pixels,0xff808080u);
    source->front()=0xff0000ffu;
    auto initial=pool.prepare({source},2,1);
    require(initial.dirty.size()==2&&initial.table[0]!=initial.table[1],"terrain page alias");
    const auto original=initial.table;
    pool.commit(initial);
    auto modified=std::make_shared<std::vector<uint32_t>>(*source);
    modified->at(Pool::pixels)=0xff00ff00u;
    auto edit=pool.prepare({modified},2,2);
    std::vector<uint32_t> pixels(Pool::pixels);
    edit.pack(pixels);
    require(edit.dirty.size()==1&&edit.dirty[0]==original[1]&&edit.table[0]==original[0]&&
        pixels.front()==0xff00ff00u,"terrain edit uploaded or displaced unchanged page");
    require(pool.prepare({source},2,2).dirty.empty(),"uncommitted texture plan changed residency");
    pool.commit(edit);
    auto clone=std::make_shared<std::vector<uint32_t>>(*modified);
    auto duplicate=pool.prepare({modified,clone},2,3);
    require(duplicate.dirty.empty()&&duplicate.table.size()==4&&duplicate.table[0]==duplicate.table[2],
            "duplicate content re-uploaded");
    Pool ranked;
    auto a=std::make_shared<std::vector<uint32_t>>(16,1u);
    auto b=std::make_shared<std::vector<uint32_t>>(16,2u);
    auto c=std::make_shared<std::vector<uint32_t>>(16,3u);
    auto warm=ranked.prepare({a,b},2,1);
    ranked.commit(warm);
    {
        Pool sampled;
        auto pair=sampled.prepare({a,b},2,1);
        uint32_t map=0;
        pair.writeMapping(&map);
        require((map&65535u)==pair.table[0]&&(map>>16)==pair.table[1],"packed page mapping");
        sampled.commit(pair);
        const std::array hits{1u<<pair.table[0]};
        require(sampled.feedback(hits,1)==1,"visible page not acknowledged");
        auto pressure=sampled.prepare({c},2,2);
        require(pressure.dirty.front()==pair.table[1],"sampled page displaced");
        sampled.commit(pressure);
        require(!sampled.feedback(std::array{1u<<pair.table[1]},1),"late feedback promoted recycled page");
    }
    const std::array<std::weak_ptr<const std::vector<uint32_t>>,1> hot{a};
    auto cold=ranked.prepare({c},2,2,hot);
    require(cold.dirty.size()==1&&cold.dirty.front()==warm.table[1],"GPU retention failed under pressure");
    auto revisit=ranked.prepare({a},2,2);
    ranked.commit(revisit);
    auto sweep=ranked.prepare({c},2,3);
    ranked.commit(sweep);
    auto d=std::make_shared<std::vector<uint32_t>>(16,4u);
    auto next=ranked.prepare({d},2,4);
    ranked.commit(next);
    require(ranked.prepare({a},2,5).dirty.empty(),"one-shot scan evicted revisited terrain");
    require(ranked.prepare({d},2,103).dirty.empty(),"current terrain not present");
    auto aged=ranked.prepare({b},2,103);
    ranked.commit(aged);
    require(ranked.prepare({a},2,104).dirty.size()==1,"terrain history never expired");
    cold.pack(pixels);
    require(pixels[0]==3&&pixels[3*Pool::size+3]==3&&!pixels[4]&&!pixels.back(),"partial terrain page padding");
    std::array<uint32_t,16> dir,words{};
    dir.fill(UINT32_MAX);
    dir[5]=dir[12]=0;
    detail::emptyBrickRuns(dir,words,{8,2,1});
    require(((words[0]>>5)&31)==4&&(words[4]&31)==4&&((words[6]>>5)&31)==1&&
            (words[8]&31)==0&&((words[0]>>15)&31)==1,"empty run crossed a row, axis or an occupied page");
    const auto terrain=saddleColumns();
    const auto bounds=detail::brickBoundsWord(*terrain.solids.front().pages[0]);
    require((bounds>>24)>=192&&(bounds&63)>=48&&((bounds>>6)&63)==0,"terrain roof rounded inward");
}

void cpu() {
    terrainPageTests();
    earthLodSeam();
    const auto volume=intervalBricks();
    const auto floor=nativeQuerySolid(volume,{{1,5,1},{0,-1,0},0,15});
    const auto ceiling=nativeQuerySolid(volume,{{1,5,1},{0,1,0},0,15});
    require(floor&&ceiling&&close(floor->distance,5)&&close(ceiling->distance,3)&&
            !nativeQuerySolid(volume,{{-2,5,1},{1,0,0},0,15}),"volume ray bridged the surveyed void");
    const auto saddle=saddleColumns();
    auto vertical=nativeQuerySolid(saddle,{{1,5,1},{0,-1,0},0,10});
    require(vertical&&close(vertical->distance,4.f,.0001f),"bilinear terrain picked a diagonal instead of the saddle");
    const auto across=nativeQuerySolid(saddle,{{0,.75f,0},{.70710678f,0,.70710678f},0,10});
    require(across&&close(across->distance,.70710678f,.0002f),"missed first of two terrain intersections");
    require(!nativeQuerySolid(saddle,{{0,1.1f,0},{.70710678f,0,.70710678f},0,10}),"empty column space was treated as solid");
    // Section coordinates are local. This chart maps y_world = 2*y_local - 1.
    auto cut=nativeQuerySolid(saddle,{{1,5,1},{0,-1,0},0,10},NativeVoxelQuerySection{"earth/saddle",{0,-1,0},-.75f});
    require(cut&&cut->cap&&close(cut->distance,4.5f),"section did not expose the measured column interior");
    oceanCoverage();
    const auto scene=structure();
    auto moved=scene;
    moved.solids[0].pose={0,0,-1,0, 0,1,0,0, 1,0,0,0, 10,11,12,1};
    NativeVoxelView mounted;
    const NativeMountedLight fixtures[]={{"layered-structure",{{1,2,3},{1,1,1}}},
                                         {"missing",{{1,2,3},{1,1,1}}}};
    appendNativeLights(mounted,moved,fixtures);
    require(mounted.pointLights.size()==1&&mounted.pointLights[0].position==NativeVec3{13,13,11},
            "fixture must follow the owner pose and disappear with its owner");
    const NativeVoxelQuerySection section{"layered-structure",{1,0,0},2};
    const NativeVoxelQueryRay voidRay{{-2,2.75f,2},{1,0,0}};
    const NativeVoxelQueryRay capRay{{-2,1.25f,2},{1,0,0}};
    const auto span=nativeOccupiedSpan(scene.solids.front(),{4,2,4});
    require(span&&*span==NativeVec3{4.f,2.f,1.f},"section span must stop at the first void");
    require(!nativeOccupiedSpan(scene.solids.front(),{4,5,4})&&
            !nativeOccupiedSpan(scene.solids.front(),{8,0,0}),"empty and out-of-grid cells have no span");
    auto thin=structure();
    auto cells=std::make_shared<NativeSolidPage>(*thin.solids.front().pages[0]);
    cells->cells[(4*8+2)*8+4].surface|=NativeSolidCell::Thin<<24;
    thin.solids.front().pages[0]=cells;
    const auto regular=nativeQuerySolid(thin,capRay,section);
    auto diagnostic=section;
    diagnostic.occupancy=true;
    const auto grid=nativeQuerySolid(thin,capRay,diagnostic);
    require(regular&&!regular->cap&&grid&&grid->cap&&grid->coordinate[0]==4,
        "only the grid section should expose unshaded occupied cells");
    auto hit=nativeQuerySolid(scene,capRay);
    require(hit && !hit->cap && close(hit->distance,2) && hit->coordinate[0]==0,"outside shell hit");
    hit=nativeQuerySolid(scene,capRay,section);
    require(hit && hit->cap && close(hit->distance,4) && hit->coordinate[0]==4 &&
        hit->cell.rgba==orange,"authored interior cap material");
    hit=nativeQuerySolid(scene,voidRay,section);
    require(hit && !hit->cap && close(hit->distance,5.5f) && hit->coordinate[0]==7 &&
        hit->cell.rgba==blue,"section reveals real cavity and back wall");
    hit=nativeQuerySolid(scene,{{.25f,2.75f,2},{1,0,0}});
    require(hit && close(hit->distance,0.f),"starting inside an occupied cell");
    require(!nativeQuerySolid(scene,{{-2,4.f,2},{1,0,0}}),"half-open boundary must not hit");
    require(!nativeQuerySolid(scene,{{-2,2.f,2},{1,0,0},0,1.f}),"far clip must bound query");
    require(!nativeQuerySolid(scene,{{.25f,2.75f,2},{0,0,0}}),"zero ray direction is invalid");
    require(!nativeQuerySolid(scene,{{1,2.f,-1},{0,0,1}},section),"parallel ray in discarded side");
    hit=nativeQuerySolid(scene,{{6,2.75f,2},{-1,0,0}});
    require(hit && close(hit->distance,2.f) && hit->coordinate[0]==7,"negative direction grid boundary");
    auto scaled=scene;
    scaled.solids.front().pose[0]=2;
    scaled.solids.front().pose[12]=6000000;
    hit=nativeQuerySolid(scaled,{{5999998,1.25f,2},{1,0,0}},section);
    require(hit && hit->cap && close(hit->distance,6.f),"large chart origin and scaled object preserve world metres");
    auto sparse=scene;
    sparse.solids.front().dimensions[0]=16;
    sparse.solids.front().pages.insert(sparse.solids.front().pages.begin(),{nullptr});
    hit=nativeQuerySolid(sparse,voidRay);
    require(hit && close(hit->distance,6.f) && hit->coordinate[0]==8,"vacant brick skip");
    auto corner=scene;
    auto cornerPage=std::make_shared<NativeSolidPage>();
    cornerPage->cells[1]=authored(blue); // zero-length side cell at the corner
    cornerPage->cells[1+8+64]=authored(orange);
    corner.solids.front().pages[0]=cornerPage;
    const auto diagonal=float(1/std::sqrt(3.));
    hit=nativeQuerySolid(corner,{{-.5f,-.5f,-.5f},{diagonal,diagonal,diagonal}});
    require(hit && hit->cell.rgba==orange,"simultaneous corner step avoids zero-length side cells");

    auto mixed=scene;
    auto mesh=std::make_shared<NativeGeometryPage>();
    mesh->sphere={0,1.25f,2,.75f};
    mixed.geometry.push_back(mesh);
    auto& fallback=mixed.draws.emplace_back();
    fallback.object="surface-fallback";
    const std::array names{fallback.object};
    require(!nativeQuerySolid(mixed,capRay,section,names),"contested fallback suppresses hidden solid pick");
    require(nativeQuerySolid(mixed,voidRay,section,names).has_value(),"unrelated fallback leaves solid pick available");

    const auto bounded=boundedSurfaces();
    const auto front=[&](float x) {return nativeQuerySolid(bounded,{{x,.5f,-2},{0,0,1}});};
    auto detail=front(.21f);
    require(detail&&detail->cell.rgba==blue&&close(detail->distance,2.7f),
        "bounded primary sheet must retain its fitted depth");
    detail=front(.43f);
    require(detail&&detail->cell.rgba==orange&&close(detail->distance,2.35f),
        "closer secondary surface must occlude the primary in its coverage");
    detail=front(.81f);
    require(detail&&detail->cell.rgba==orange&&close(detail->distance,2.35f),
        "secondary surface must survive beyond the primary footprint");
    require(!front(.56f),"edge coverage must preserve the gap inside an occupied cell");
    const auto reverse=nativeQuerySolid(bounded,{{.43f,.5f,2},{0,0,-1}});
    require(reverse&&reverse->cell.rgba==blue&&close(reverse->distance,1.3f),
        "thin layers must sort by ray distance from either side");

    NativeVoxelScene joined;
    auto ground=std::make_shared<NativeSolidPage>();
    ground->displayCells.resize(NativeSolidPage::cellCount);
    for(uint32_t index=0;index<2u;++index) {
        constexpr uint32_t flags=NativeSolidCell::Occupied|NativeSolidCell::Contour|NativeSolidCell::Thin;
        ground->cells[index]={blue,127u<<8,flags<<24,index==0u?-.005f:.005f};
    }
    auto& pavement=joined.solids.emplace_back();
    pavement.object="pavement";pavement.dimensions={2,1,1};pavement.cellSize=1.f;
    pavement.pages.push_back(ground);
    const auto cosine=float(1/std::sqrt(1.04));
    const NativeVoxelQueryRay grazing{{-1,.9f,.5f},{cosine,-.2f*cosine,0.f}};
    require(!nativeQuerySolid(joined,grazing),"unjoined contours leave the expected analytical crack");
    for(uint32_t index=0;index<2u;++index) {
        NativeSolidDisplayPatch patch;
        patch.projectionAndCount=1;
        patch.continuation=1u<<(index==0u?12u:4u);
        ground->displayCells[index]=std::bit_cast<NativeSolidCell>(patch);
    }
    const auto paved=nativeQuerySolid(joined,grazing);
    require(paved&&paved->coordinate[0]==0u&&close(paved->distance,2.f/cosine-.001f)&&paved->cell.rgba==blue,
        "certified pavement crossing fills only the missed visual cell interval");
    require(-1.f+cosine*paved->distance<1.f,
        "continuation must resolve a chart inside the owner cell to avoid wrapping at its edge");
    auto unjoined=grazing;
    unjoined.origin[2]=.25f;
    require(!nativeQuerySolid(joined,unjoined),"continuation must not seal an uncertified edge segment");
    const NativeVoxelQueryRay below{{3,.1f,.5f},{-cosine,.2f*cosine,0}};
    require(!nativeQuerySolid(joined,below),"a visual road continuation must not extend upward rays");

    const auto file=std::filesystem::temp_directory_path()/
        ("voxel-continuation-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".vxdraw");
    writeNativeVoxelScene(file,joined);
    std::ifstream stream(file,std::ios::binary);
    char version[8]{};
    stream.read(version,8);
    stream.close();
    const auto read=readNativeVoxelScene(file);
    std::filesystem::remove(file);
    require(std::string_view(version,8)=="VXDRAW11"&&!read.solids.front().surfaceTexels&&
        nativeQuerySolid(read,grazing).has_value(),"continuation-only display metadata requires a VXDRAW11 round trip");
}

void writeCapture(const std::filesystem::path& path,const NativeVoxelFrame& frame) {
    auto pixels=nativeSrgbPreview(frame,1.f);
    std::ofstream image(path,std::ios::binary);
    image<<"P6\n"<<frame.extent.width<<' '<<frame.extent.height<<"\n255\n";
    image.write(reinterpret_cast<const char*>(pixels.data()),std::streamsize(pixels.size()));
    require(bool(image),"could not write section capture");
}

float depthAt(const NativeVoxelView& view,const NativeVoxelQueryHit& hit) {
    const float x=view.eye[0]+hit.distance,y=view.eye[1],z=view.eye[2];
    const auto& m=view.viewProjection;
    return (m[2]*x+m[6]*y+m[10]*z+m[14])/(m[3]*x+m[7]*y+m[11]*z+m[15]);
}

void checkHierarchyFrame(const NativeVoxelFrame& linear,const NativeVoxelFrame& hierarchical) {
    require(linear.solidHierarchyNodes==0&&hierarchical.solidHierarchyNodes==2*hierarchical.solidInstances-1,
        "the two frames must exercise different traversal paths");
    require(linear.depth==hierarchical.depth&&linear.rgba==hierarchical.rgba&&
        linear.objectIds==hierarchical.objectIds&&linear.objects==hierarchical.objects&&linear.motion==hierarchical.motion,
        "instance hierarchy changed rendered color, depth, object identity or motion");
}

void instanceHierarchyGpu(NativeVoxelRenderer& renderer,size_t centre) {
    auto scene=structure();
    auto distractor=scene.solids.front();
    for(int index=0;index<16;++index) {
        distractor.object="off-axis-"+std::to_string(index);
        distractor.pose[12]=float(24+index*6);
        distractor.pose[14]=float(index%3)*7.f;
        scene.solids.push_back(distractor);
    }
    auto twin=scene.solids.front();
    twin.object="later-tie";
    auto otherPage=std::make_shared<NativeSolidPage>(*twin.pages.front());
    for(auto& cell:otherPage->cells)if(cell.surface)cell.rgba=orange;
    twin.pages.front()=otherPage;
    const auto twinIndex=scene.solids.size();
    scene.solids.push_back(twin);

    NativeSolidInstance pane;
    pane.object="foreground-glass";
    pane.origin={1,0,-2};
    pane.cellSize=1;
    pane.dimensions={2,3,1};
    pane.glass=true;
    auto glass=std::make_shared<NativeSolidPage>();
    constexpr uint32_t paneFlags=NativeSolidCell::Occupied|NativeSolidCell::Thin|
        NativeSolidCell::Contour|NativeSolidCell::Glass;
    for(uint32_t y=0;y<3;++y)for(uint32_t x=0;x<2;++x)
        glass->cells[8*y+x]={0x384eb090u,127u<<16,(paneFlags<<24)|0x00ff0030u,0.f,127u<<16};
    pane.pages.push_back(glass);
    scene.solids.push_back(pane);

    const auto view=nativePerspectiveView({2,1.25f,-5},{2,1.25f,2},.8f,1.f,.1f,150.f);
    auto linear=view,accelerated=view;
    linear.layer=accelerated.layer=NativeVoxelLayer::BaseColor;
    linear.accelerateSolidInstances=false;
    renderer.resetHistory();
    const auto ordered=renderer.render(scene,linear);
    renderer.resetHistory();
    const auto chosen=renderer.render(scene,accelerated);
    checkHierarchyFrame(ordered,chosen);
    require(chosen.objects[chosen.objectIds[centre]]=="layered-structure",
        "coincident opaque layers did not preserve the earlier instance");

    auto moved=scene;
    moved.solids.front().pose[13]=.2f;
    moved.solids[twinIndex].pose[14]=8.f;
    renderer.resetHistory();
    renderer.render(scene,linear);
    const auto movedLinear=renderer.render(moved,linear);
    renderer.resetHistory();
    renderer.render(scene,accelerated);
    const auto movedAccelerated=renderer.render(moved,accelerated);
    checkHierarchyFrame(movedLinear,movedAccelerated);
    require(movedAccelerated.solidPagesUploaded==0&&movedAccelerated.motion[4*centre+3]>.5f,
        "instance hierarchy motion reuploaded geometry or lost motion");

    auto opened=moved;
    auto damaged=std::make_shared<NativeSolidPage>(*opened.solids.front().pages.front());
    for(size_t i=0;i<64;++i)damaged->cells[i]={}; // Remove the front z=0 slice.
    opened.solids.front().pages.front()=damaged;
    ++opened.revision;
    ++opened.contentRevision;
    renderer.resetHistory();
    const auto openedLinear=renderer.render(opened,linear);
    renderer.resetHistory();
    const auto openedAccelerated=renderer.render(opened,accelerated);
    checkHierarchyFrame(openedLinear,openedAccelerated);
    require(openedAccelerated.depth[centre]<movedAccelerated.depth[centre],
        "rendered hierarchy did not expose the edited opening");

    linear.section=accelerated.section=NativeVoxelSection{"layered-structure",2,.5f,false};
    renderer.resetHistory();
    const auto cutLinear=renderer.render(moved,linear);
    renderer.resetHistory();
    checkHierarchyFrame(cutLinear,renderer.render(moved,accelerated));

    NativeVoxelScene shadowScene;
    NativeSolidInstance receiver;
    receiver.object="hierarchy-shadow-receiver";
    receiver.cellSize=1.f;
    receiver.dimensions={8,1,8};
    auto floor=std::make_shared<NativeSolidPage>();
    for(size_t z=0;z<8;++z)for(size_t x=0;x<8;++x)floor->cells[z*64+x]=authored(0xffc0c0c0u);
    receiver.pages.push_back(floor);
    shadowScene.solids.push_back(receiver);
    for(int index=0;index<12;++index) {
        receiver.object="shadow-outlier-"+std::to_string(index);
        receiver.pose[12]=-30.f-float(index)*8.f;
        shadowScene.solids.push_back(receiver);
    }
    NativeSolidInstance blocker;
    blocker.object="hierarchy-offscreen-shadow-caster";
    blocker.cellSize=1.f;
    blocker.origin={5,2,3};
    blocker.dimensions={2,1,2};
    auto wall=std::make_shared<NativeSolidPage>();
    for(size_t z=0;z<2;++z)for(size_t x=0;x<2;++x)wall->cells[z*64+x]=authored(0xff343434u);
    blocker.pages.push_back(wall);
    accelerated=nativePerspectiveView({4.25f,8,4.25f},{4.25f,1,4.25f},{0,0,-1},.6f,1.f,.1f,80.f);
    accelerated.layer=NativeVoxelLayer::Direct;
    accelerated.sunDirection={.6f,.8f,0};
    accelerated.sunlight={8,8,8};
    renderer.resetHistory();
    const auto lit=renderer.render(shadowScene,accelerated);
    shadowScene.solids.push_back(blocker);
    ++shadowScene.revision;
    ++shadowScene.contentRevision;
    linear=accelerated;
    linear.accelerateSolidInstances=false;
    renderer.resetHistory();
    const auto shadowedLinear=renderer.render(shadowScene,linear);
    renderer.resetHistory();
    const auto shadowedAccelerated=renderer.render(shadowScene,accelerated);
    checkHierarchyFrame(shadowedLinear,shadowedAccelerated);
    require(lit.depth[centre]==shadowedAccelerated.depth[centre]&&
        lit.rgba[4*centre]>.25f&&shadowedAccelerated.rgba[4*centre]<lit.rgba[4*centre]*.15f,
        "direct-light parity did not exercise an occluding instance outside the centre primary ray");
}

void movingSurfaceColor(NativeVoxelRenderer& renderer,size_t centre) {
    NativeVoxelScene scene;
    const auto add=[&](std::string name,float x,uint32_t color,bool fine) {
        auto& solid=scene.solids.emplace_back();
        solid.object=std::move(name);
        solid.origin={-.5f,0,0};solid.pose[12]=x;
        solid.dimensions={1,1,1};solid.cellSize=1;
        auto page=std::make_shared<NativeSolidPage>();
        auto cell=authored(0xff303030u);
        cell.surface|=(NativeSolidCell::Contour|NativeSolidCell::ColorPatch)<<24u;
        cell.normal=129u<<16u|(2u|(fine?NativeSolidCell::colorPatchFine:0u))<<24u;
        cell.shadingNormal=129u<<16u;
        cell.emission=fine?5u:1u;
        page->cells[0]=cell;
        solid.pages.push_back(page);
        auto texels=std::make_shared<std::vector<uint32_t>>((fine?8:1)*NativeSolidInstance::texelsPerTile,color);
        // A fine chart begins at the fifth tile. Sampling the start of this
        // source accidentally would give magenta instead of the authored green.
        if(fine)std::fill_n(texels->begin(),4*NativeSolidInstance::texelsPerTile,0xffee00eeu);
        solid.surfaceTexels=std::move(texels);
    };
    add("red coarse chart",-2,0xff0808f2u,false);
    add("green fine chart",2,0xff08f208u,true);
    auto shared=scene.solids.front();
    shared.object="second red chart";shared.pose[12]=5;
    scene.solids.push_back(std::move(shared));
    const auto camera=[](float x,float distance) {
        auto view=nativePerspectiveView({x,.5f,-distance},{x,.5f,.5f},.67f,1.f,.1f,100.f);
        view.layer=NativeVoxelLayer::BaseColor;
        return view;
    };
    require(renderer.render(scene,camera(1,16)).textureUploadBytes>0,"initial colour atlas was not published");
    const auto sample=[&](size_t i,uint32_t channel,bool expectUpload) {
        const auto& solid=scene.solids[i];
        const auto frame=renderer.render(scene,camera(solid.pose[12],3.f));
        const auto id=frame.objectIds[centre];
        require(id!=0&&frame.objects.at(id)==solid.object,"camera did not isolate the intended chart");
        const auto* rgb=frame.rgba.data()+4*centre;
        require(rgb[channel]>.65f&&rgb[(channel+1)%3]<.10f&&rgb[(channel+2)%3]<.10f,
            "solid sampled a neighbouring object's chart or the wrong aligned tile");
        require((frame.textureUploadBytes>0)==expectUpload&&frame.solidUploadBytes==0,
            "camera motion or a chart edit triggered the wrong colour or solid upload");
    };
    sample(1,1,false);sample(0,0,false);sample(2,0,false);
    auto edited=std::make_shared<std::vector<uint32_t>>(*scene.solids[1].surfaceTexels);
    std::fill(edited->begin()+4*NativeSolidInstance::texelsPerTile,edited->end(),0xfff20808u);
    scene.solids[1].surfaceTexels=std::move(edited);
    sample(1,2,true);sample(1,2,false);
}

void gpu(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    const auto path=directory/"layered-structure.vxdraw";
    writeNativeVoxelScene(path,structure());
    const auto scene=readNativeVoxelScene(path);
    constexpr uint32_t side=257;
    constexpr uint32_t centre=side*side/2;
    NativeVoxelRenderer renderer({side,side});
    auto view=nativePerspectiveView({-5,1.25f,2},{2,1.25f,2},.8f,1.f,.1f,100.f);
    view.layer=NativeVoxelLayer::BaseColor;
    {
        const auto terrain=saddleColumns();
        auto camera=nativePerspectiveView({1,5,1},{1,0,1},{0,0,-1},.65f,1.f,.1f,20.f);
        camera.layer=NativeVoxelLayer::BaseColor;
        const auto direct=renderer.render(terrain,camera);
        const auto& m=camera.viewProjection;
        const float depth=(m[2]+m[6]+m[10]+m[14])/(m[3]+m[7]+m[11]+m[15]);
        require(direct.geometryUploadBytes==0&&direct.solidPagesUploaded==1&&direct.objectIds[centre]&&
                close(direct.depth[centre],depth,2.e-6f),"GPU height column disagrees with CPU saddle or used a mesh");
        if(!std::getenv("VSGRAYSIM_NATIVE_REFERENCE_SOLID_DIRECTORY")&&!std::getenv("VSGRAYSIM_REFERENCE_TERRAIN_UPLOAD"))
            require(direct.generatedTerrainBricks==1&&direct.solidUploadBytes==sizeof(detail::TerrainBuildJob),
                    "expected a GPU-generated terrain page");
        const auto cached=renderer.render(terrain,camera);
        require(!cached.solidUploadBytes&&cached.depth==direct.depth,"static terrain brick not reused");
        require(direct.terrainTextureFeedback==1&&direct.terrainTextureUploads==1&&!cached.terrainTextureUploads&&cached.terrainTextureReused==1&&
            (direct.terrainHeightBricks==1||std::getenv("VSGRAYSIM_NATIVE_REFERENCE_SOLID_DIRECTORY")),
            "static height or texture cache not used");
        const auto settled=renderer.render(terrain,camera);
        require((settled.solidPrimaryReused||std::getenv("VSGRAYSIM_NATIVE_REFERENCE_SOLID_DIRECTORY"))&&
            settled.depth==cached.depth&&settled.motion==cached.motion,"stable hit and motion reuse");
        auto repainted=terrain;
        auto& chart=repainted.solids.front().surfaceTexels;
        chart=std::make_shared<const std::vector<uint32_t>>(chart->size(),0xff0000ffu);
        const auto changed=renderer.render(repainted,camera);
        require(changed.terrainTextureUploads==1&&changed.terrainTextureBytes==16384&&
                !changed.solidUploadBytes&&changed.depth==direct.depth&&changed.rgba!=direct.rgba,
                "texture page edit did not preserve geometry and replace colour");
        const auto revisit=renderer.render(terrain,camera);
        require(!revisit.terrainTextureUploads&&revisit.terrainTextureReused==1&&
                (!revisit.terrainDeviceMapping||revisit.terrainCandidateBytes==16384)&&revisit.rgba==direct.rgba&&revisit.depth==direct.depth,
                "returning to an inactive chart re-uploaded or addressed the wrong physical slot");
        if(direct.terrainDeviceMapping) {
            // Fill every physical slot with distinct pages. Replacing a single
            // page must not evict any of the other active logical addresses.
            const size_t count=direct.terrainTextureCapacity/16384;
            auto saturated=terrain;
            auto pages=std::make_shared<std::vector<uint32_t>>(count*4096,0xff00aa00u);
            for(size_t i=0;i<count;++i)(*pages)[i*4096]=0xff800000u+uint32_t(i);
            saturated.solids.front().surfaceTexels=pages;
            const auto fill=renderer.render(saturated,camera);
            auto replacement=std::make_shared<std::vector<uint32_t>>(*pages);
            std::fill_n(replacement->begin(),4096,0xffaa0000u);
            auto patched=saturated;
            patched.solids.front().surfaceTexels=replacement;
            renderer.enqueue(patched,camera);
            renderer.enqueue(saturated,camera);
            const auto edit=renderer.collect(),restore=renderer.collect();
            require(fill.terrainTextureUploads==count&&edit.terrainTextureEvictions==1&&
                    restore.terrainTextureEvictions==1&&restore.terrainTextureUploads==1&&
                    restore.terrainTextureReused==count-1&&edit.rgba!=fill.rgba&&restore.rgba==fill.rgba&&
                    restore.depth==fill.depth,"full GPU chart cache damaged a reserved slot");
        }
        camera=nativePerspectiveView({1.1f,5,1},{1,0,1},{0,0,-1},.65f,1.f,.1f,20.f);
        camera.layer=NativeVoxelLayer::BaseColor;
        require(!renderer.render(repainted,camera).solidPrimaryReused,"camera change reused stale primary hits");
        writeCapture(directory/"height-column.ppm",direct);
        // Regional terrain is eligible for the virtual chart pool even
        // without an earth/ object name. A non-interactive replay still
        // exercises the original atlas and must agree on hit geometry.
        auto local=terrain;
        local.solids.front().object="regional/saddle";
        camera.layer=NativeVoxelLayer::Combined;
        const auto reference=renderer.render(local,camera);
        camera.frameBudgetMs=1000.f;
        camera.resourcePriority=2;
        const auto live=renderer.render(local,camera);
        if(live.qualityBudgetMs>0){
            const auto stable=renderer.render(local,camera);
            require(live.terrainTextureCapacity&&stable.terrainTextureReused==1&&
                    !stable.terrainTextureUploads&&stable.depth==reference.depth&&
                    stable.objectIds==reference.objectIds,"regional page mapping altered hit geometry or reuploaded");
            camera.frameBudgetMs=0;
            const auto restored=renderer.render(local,camera);
            require(!restored.terrainTextureCapacity&&restored.depth==reference.depth&&
                    restored.objectIds==reference.objectIds,"regional reference replay retained a virtual page");
        }
    }
    {
        auto a=rasterFixture(0),b=rasterFixture(1);
        auto camera=nativePerspectiveView({4,10,4},{4,0,4},{0,0,-1},.8f,1.f,.1f,30.f);
        camera.layer=NativeVoxelLayer::BaseColor;
        const auto first=renderer.render(a,camera);
        require(first.objectIds[centre]!=0,"terrain allocation returned an empty directory");
        const auto warm=renderer.render(a,camera);
        require(!warm.solidUploadBytes&&first.depth==warm.depth,"warm terrain regenerated");
        const auto hot=renderer.render(a,camera);
        require(!hot.terrainRequestBytes&&!hot.terrainDeviceMisses&&hot.depth==first.depth&&
                hot.objectIds==first.objectIds,"unchanged slot did not reuse GPU directory");
        renderer.enqueue(b,camera);
        renderer.enqueue(a,camera);
        const auto second=renderer.collect();
        const auto restored=renderer.collect();
        require(first.rgba!=second.rgba&&first.depth!=second.depth&&
                first.depth==restored.depth&&first.rgba==restored.rgba,
                "in-flight terrain eviction changed a previous generation");
        if(first.terrainDevicePages) {
            require(first.terrainDeviceMisses==1&&first.terrainElevationBytes==83*4&&
                !warm.terrainDeviceMisses&&second.terrainDeviceEvicted==1&&
                restored.terrainDeviceEvicted==1&&restored.terrainDeviceResident==1,
                "device page allocator missed replacement or submitted a hot page");
        }
        // A model-only frame may borrow the same allocation, but cannot
        // overwrite the dormant terrain partition or re-use its addresses.
        auto together=a;
        auto model=b.solids.front();
        model.object="test/retained";
        model.pose[12]+=2.f;
        together.solids.push_back(model);
        NativeVoxelScene onlyModel;
        onlyModel.solids.push_back(model);
        const auto both=renderer.render(together,camera);
        renderer.enqueue(onlyModel,camera);
        renderer.enqueue(together,camera);
        const auto solo=renderer.collect();
        const auto returned=renderer.collect();
        require(!solo.terrainDevicePages&&both.rgba==returned.rgba&&both.depth==returned.depth&&
                (!both.terrainDevicePages||(!returned.terrainDeviceMisses&&!returned.terrainElevationBytes)),
                "model-only cut overwrote the dormant terrain partition");
        // Drop provenance and force a new pool before comparing the CPU reference.
        renderer.render(NativeVoxelScene{},camera);
        a.earthDemand.reset();
        const auto reference=renderer.render(a,camera);
        require(!reference.terrainDevicePages&&reference.objectIds==first.objectIds&&
                reference.depth==first.depth&&reference.rgba==first.rgba,"GPU raster disagrees with reference");
    }
    const auto exterior=renderer.render(scene,view);
    require(exterior.solidPagesUploaded==1,"solid structure initial upload");
    writeCapture(directory/"exterior.ppm",exterior);
    // An annotation is visible only in SDR output. The world line behind
    // the front wall is occluded while an equally placed HUD stroke is not.
    const auto frameWithoutLines=renderer.render(scene,view,NativeVoxelReadback::DisplayRgba8);
    {
        std::vector<NativeVoxelFrame> leases;
        for(int i=0;i<5;++i) {
            auto varied=view;
            varied.exposure*=float(i+1);
            leases.push_back(renderer.render(scene,varied,NativeVoxelReadback::MappedDisplay));
        }
        require(std::ranges::equal(leases.front().displayBytes(),frameWithoutLines.displayRgba),
            "reusing a frame slot overwrote a consumer's mapped color");
        if(frameWithoutLines.gpuDisplayConversion) {
            require(leases[0].mappedDisplay&&leases[3].mappedDisplay&&!leases[4].mappedDisplay&&
                    leases[4].displayBytes().size()==side*side*4,"mapped readback lease limit");
            leases.clear();
            renderer.enqueue(scene,view,NativeVoxelReadback::MappedDisplay);
            const auto ticket=renderer.displayCompletion();
            require(ticket.valid(),"mapped completion unavailable");
            renderer.enqueue(scene,view,NativeVoxelReadback::MappedDisplay);
            const auto next=renderer.displayCompletion();
            require(next.valid()&&ticket.get().serial+1==next.get().serial&&
                    ticket.get().ready<=next.get().ready&&ticket.get().pixels!=next.get().pixels&&
                    std::equal(frameWithoutLines.displayRgba.begin(),frameWithoutLines.displayRgba.end(),ticket.get().pixels.get()),
                    "independent mapped delivery or frame ordering failed");
            require(renderer.collect().mappedDisplay==ticket.get().pixels&&renderer.collect().mappedDisplay==next.get().pixels,
                    "retiring a frame must preserve its published lease");
            require(bool(renderer.render(scene,view,NativeVoxelReadback::MappedDisplay).mappedDisplay),
                "releasing a lease did not restore bounded readback");
        }
    }
    {
        NativeVoxelScene streamed;
        auto geometry=std::make_shared<NativeGeometryPage>();
        geometry->vertices={{{0,-4,-4},{-1,0,0},{0,0}},{{0,1,8},{-1,0,0},{.5f,1}},{{0,7,-4},{-1,0,0},{1,0}}};
        geometry->indices={0,1,2};
        streamed.geometry.push_back(geometry);
        streamed.draws.push_back({"ortho-test",0,0});
        streamed.draws.front().terrain=true;
        NativeTexturePage page{2048,1200,std::vector<uint8_t>(2048*1200*4,255)};
        for(size_t i=0;i<page.rgba.size();i+=4)page.rgba[i+1]=0;
        streamed.textures.push_back(publishNativeTexturePage(std::move(page)));
        streamed.orthoCovers.push_back({0,publishNativeTexturePage({1,1,{0,255,0,255}})});
        renderer.enqueue(streamed,view);
        renderer.enqueue(streamed,view);
        const auto first=renderer.collect(),last=renderer.collect();
        const auto full=renderer.render(streamed,view);
        streamed.orthoCovers.clear();
        const auto reference=renderer.render(streamed,view);
        require(first.terrainStripBytes==(8u<<20)&&last.textureUploadBytes==2048*176*4&&
                first.terrainCoversBound==1&&last.terrainCoversBound==1&&!full.terrainCoversBound&&
                !full.textureUploadBytes&&first.rgba==last.rgba&&full.rgba!=last.rgba&&
                full.rgba==reference.rgba&&full.depth==first.depth,
                "partial terrain imagery exposed a strip or uploaded twice");
    }
    view.overlayLines.push_back({{1,1.25f,1},{1,1.25f,3},{1,0,0,1},6});
    const auto occluded=renderer.render(scene,view,NativeVoxelReadback::DisplayRgba8);
    require(std::equal(occluded.displayRgba.begin()+4*centre,occluded.displayRgba.begin()+4*centre+4,
        frameWithoutLines.displayRgba.begin()+4*centre),"an annotation behind a solid leaks through");
    view.overlayLines.back().from[0]=view.overlayLines.back().to[0]=-1.f;
    const auto foreground=renderer.render(scene,view,NativeVoxelReadback::DisplayRgba8);
    require(foreground.displayRgba[4*centre]==255&&foreground.displayRgba[4*centre+1]==0,
        "a foreground annotation is missing");
    view.overlayLines.back()={{12,float(side)/2,0},{float(side-12),float(side)/2,0},
        {0,.5f,0,1},5,NativeVoxelOverlaySpace::Pixels};
    view.exposure=.2f;
    const auto dimHud=renderer.render(scene,view,NativeVoxelReadback::DisplayRgba8);
    view.exposure=4.f;
    const auto brightHud=renderer.render(scene,view,NativeVoxelReadback::DisplayRgba8);
    require(dimHud.displayRgba[4*centre+1]>=186&&dimHud.displayRgba[4*centre+1]<=190&&
        std::equal(dimHud.displayRgba.begin()+4*centre,dimHud.displayRgba.begin()+4*centre+4,
            brightHud.displayRgba.begin()+4*centre),"HUD color must not change with exposure");
    view.exposure=1.f;
    const auto rawWithHud=renderer.render(scene,view);
    require(rawWithHud.rgba==exterior.rgba&&rawWithHud.depth==exterior.depth&&rawWithHud.objectIds==exterior.objectIds,
        "overlay has contaminated HDR, depth, or scene object IDs");
    view.overlayLines.clear();
    view.section=NativeVoxelSection{"layered-structure",0,.5f,false};
    const auto sectioned=renderer.render(scene,view);
    const NativeVoxelQuerySection section{"layered-structure",{1,0,0},2};
    const auto cap=nativeQuerySolid(scene,{view.eye,{1,0,0}},section);
    require(cap && cap->cap,"CPU sectioned centre must hit partition");
    require(sectioned.objectIds[centre]!=0 && sectioned.objects[sectioned.objectIds[centre]]=="layered-structure" &&
        close(sectioned.depth[centre],depthAt(view,*cap),2.e-6f),"GPU sectioned centre agrees with CPU ID and depth");
    require(sectioned.rgba[centre*4]>sectioned.rgba[centre*4+2],"GPU cap shows orange authored material");
    require(sectioned.solidUploadBytes==0,"moving plane does not upload solid pages");
    writeCapture(directory/"section.ppm",sectioned);
    auto inspected=structure();
    auto gridPage=std::make_shared<NativeSolidPage>(*inspected.solids.front().pages.front());
    for(auto& cell:gridPage->cells)if(cell.rgba==orange)cell.surface|=NativeSolidCell::Thin<<24;
    inspected.solids.front().pages[0]=gridPage;
    ++inspected.revision;
    const auto sheet=renderer.render(inspected,view);
    view.section->occupancy=true;
    const auto gridCut=renderer.render(inspected,view);
    auto gridSection=section;
    gridSection.occupancy=true;
    const auto gridCap=nativeQuerySolid(inspected,{view.eye,{1,0,0}},gridSection);
    require(gridCap&&gridCap->cap&&close(gridCut.depth[centre],depthAt(view,*gridCap),2.e-6f)&&
        gridCut.depth[centre]>sheet.depth[centre]&&gridCut.solidUploadBytes==0,
        "occupancy section must match CPU and expose the physical partition without reupload");
    view=nativePerspectiveView({-5,2.75f,2},{2,2.75f,2},.8f,1.f,.1f,100.f);
    view.layer=NativeVoxelLayer::BaseColor;
    view.section=NativeVoxelSection{"layered-structure",0,.5f,false};
    const auto cavity=renderer.render(scene,view);
    const auto wall=nativeQuerySolid(scene,{view.eye,{1,0,0}},section);
    require(wall && !wall->cap && close(cavity.depth[centre],depthAt(view,*wall),2.e-6f),
        "GPU opens cavity to CPU reference back-wall depth");
    require(cavity.rgba[centre*4]<cavity.rgba[centre*4+2],"GPU cavity exposes blue rear wall");
    writeCapture(directory/"cavity.ppm",cavity);
    auto interior=view;
    interior.layer=NativeVoxelLayer::Combined;
    interior.sunlight={};interior.skyLight={};
    const auto darkRoom=renderer.render(scene,interior);
    const NativeMountedLight bulb{"layered-structure",{{2.6f,2.75f,2.f},{8,8,8},.05f,5.f}};
    appendNativeLights(interior,scene,{&bulb,1});
    const auto litRoom=renderer.render(scene,interior);
    interior.pointLights.front().position[0]=-.4f;
    const auto behindWall=renderer.render(scene,interior);
    require(litRoom.rgba[4*centre+2]>darkRoom.rgba[4*centre+2]+.01f&&
            litRoom.rgba[4*centre+2]>behindWall.rgba[4*centre+2]+.01f&&
            litRoom.depth==darkRoom.depth&&litRoom.objectIds==darkRoom.objectIds&&litRoom.solidUploadBytes==0,
            "interior lamp must light cavity, be shadowed by wall and preserve geometry");
    // The inspection plane hides the front wall only for the eye. It
    // must not leak daylight into a sealed room. Open a real window in
    // the same wall, then close it and verify visibility is invalidated.
    auto openRoom=scene;
    auto aperture=std::make_shared<NativeSolidPage>(*scene.solids.front().pages.front());
    for(size_t z:{3,4})for(size_t y:{5,6})
        aperture->cells[(z*NativeSolidPage::edge+y)*NativeSolidPage::edge]={};
    openRoom.solids.front().pages[0]=aperture;
    ++openRoom.revision;
    auto daylight=interior;
    daylight.pointLights.clear();
    daylight.sunDirection={-.9950372f,.09950372f,0};
    daylight.sunlight={3,3,3};
    const auto closed=renderer.render(scene,daylight);
    const auto window=renderer.render(openRoom,daylight);
    auto glazed=openRoom;
    auto tinted=std::make_shared<NativeSolidPage>(*aperture);
    for(size_t z:{3,4})for(size_t y:{5,6}) {
        auto& pane=tinted->cells[(z*NativeSolidPage::edge+y)*NativeSolidPage::edge];
        pane=authored(0x80ffffffu);
        pane.normal=127u;
        pane.surface|=(NativeSolidCell::Contour|NativeSolidCell::Glass|NativeSolidCell::Thin)<<24;
    }
    glazed.solids.front().pages[0]=tinted;
    glazed.revision+=2;
    const auto filtered=renderer.render(glazed,daylight);
    require(filtered.rgba[4*centre+2]>closed.rgba[4*centre+2]+.01f &&
            filtered.rgba[4*centre+2]<window.rgba[4*centre+2]-.01f &&
            filtered.depth[centre]==window.depth[centre],
            "glass must attenuate direct daylight between an open window and a sealed wall");
    const auto resealed=renderer.render(scene,daylight);
    require(window.rgba[4*centre+2]>closed.rgba[4*centre+2]+.01f&&
            close(closed.rgba[4*centre+2],resealed.rgba[4*centre+2],.001f)&&
            window.depth[centre]==closed.depth[centre],
            "actual aperture must let sunlight into the room while a view section must not");
    auto enlarged=scene;
    auto extra=enlarged.solids.front();
    extra.object="second-structure";
    extra.pose[14]=7;
    auto secondPage=std::make_shared<NativeSolidPage>(*extra.pages.front());
    secondPage->cells.front().rgba=orange;
    extra.pages.front()=secondPage;
    enlarged.solids.push_back(extra);
    const auto expanded=renderer.render(enlarged,view);
    constexpr auto pageBytes=sizeof(NativeSolidPage::Cells);
    require(expanded.solidPagesUploaded==1 && expanded.solidPagesReused==1 &&
        expanded.solidPoolCopyBytes==pageBytes && expanded.solidPoolBytes==2*pageBytes &&
        expanded.solidPoolPeakBytes==3*pageBytes,"pool growth copies resident pages on device");
    require(close(expanded.depth[centre],cavity.depth[centre],2.e-6f),"pool growth preserves retained depth");

    auto reordered=enlarged;
    std::swap(reordered.solids[0],reordered.solids[1]);
    const auto changedOrder=renderer.render(reordered,view);
    require(!changedOrder.solidDirectoryReused&&changedOrder.solidPagesUploaded==0&&
        changedOrder.rgba==expanded.rgba&&changedOrder.depth==expanded.depth&&
        changedOrder.objects.at(changedOrder.objectIds[centre])=="layered-structure",
        "address tables follow reordered instances while retaining the underlying pages");
    reordered.solids.front().pose[14]+=1.f;
    const auto stableDirectory=renderer.render(reordered,view);
    require((std::getenv("VSGRAYSIM_NATIVE_REFERENCE_SOLID_DIRECTORY")||stableDirectory.solidDirectoryReused)&&
        stableDirectory.solidPagesReused==2&&stableDirectory.solidPagesUploaded==0&&
        close(stableDirectory.depth[centre],expanded.depth[centre],2.e-6f),
        "pose-only changes reuse the completed dense address table");

    const auto reduced=renderer.render(scene,view);
    const auto reducedAgain=renderer.render(scene,view);
    require(reduced.solidPagesResident==2&&reducedAgain.solidPagesResident==2&&
            (std::getenv("VSGRAYSIM_NATIVE_REFERENCE_SOLID_DIRECTORY")||reducedAgain.solidDirectoryReused)&&
            !reducedAgain.solidPagesUploaded,"spare pages caused an active directory rebuild");
    const auto returned=renderer.render(enlarged,view);
    require(!returned.solidPagesUploaded&&returned.solidPagesReused==2,"returning to a warm page triggered upload");

    auto fallback=std::make_shared<NativeGeometryPage>();
    fallback->vertices={{{0,0,0},{-1,0,0},{0,0}},{{0,0,4},{-1,0,0},{1,0}},{{0,4,0},{-1,0,0},{0,1}}};
    fallback->indices={0,1,2};
    fallback->sphere=nativePageSphere(*fallback);
    enlarged.geometry.push_back(fallback);
    auto& draw=enlarged.draws.emplace_back();
    draw.object=extra.object;
    draw.pose=extra.pose;
    view.solidPageBudgetBytes=pageBytes;
    const auto limited=renderer.render(enlarged,view);
    require(limited.solidInstances==1 && limited.solidFallbackObjects==std::vector<std::string>{extra.object} &&
        limited.solidPagesUploaded==0 && limited.solidPagesEvicted==1 && limited.solidPoolCopyBytes==pageBytes &&
        limited.solidPoolBytes==pageBytes,"soft budget preserves complete solid while reporting whole-object fallback");
    require(close(limited.depth[centre],cavity.depth[centre],2.e-6f),"budget shrink preserves retained depth");
    view.section=NativeVoxelSection{extra.object,0,.5f,false};
    const auto selected=renderer.render(enlarged,view);
    require(selected.solidInstances==2 && selected.solidFallbackObjects.empty() &&
        selected.solidWorkingSetBytes==2*pageBytes,"model selected for a section is pinned under soft pressure");
    auto moved=enlarged;
    moved.solids.front().pose[13]=.2f;
    const auto motion=renderer.render(moved,view);
    require(motion.solidPagesUploaded==0 && motion.motion[centre*4+3]>.5f &&
        std::abs(motion.motion[centre*4+1])>.001f,"pose-only change preserves pages and emits motion");

    view.section.reset();
    view.traceSolidVoxels=false;
    const auto released=renderer.render(enlarged,view);
    require(released.solidInstances==0 && released.solidPoolBytes==0 &&
        released.solidPagesEvicted==2,"completed view switch releases solid arena");

    {
        const auto volume=intervalBricks();
        auto sideView=nativePerspectiveView({-2,5,1},{1,5,1},.65f,1.f,.1f,20.f);
        sideView.layer=NativeVoxelLayer::BaseColor;
        const auto gap=renderer.render(volume,sideView);
        require(!gap.objectIds[centre]&&!gap.geometryUploadBytes&&gap.solidPagesUploaded==2,
                "GPU filled a void or uploaded empty terrain bricks");
        auto below=nativePerspectiveView({1,5,1},{1,8,1},{0,0,1},.65f,1.f,.1f,20.f);
        below.layer=NativeVoxelLayer::BaseColor;
        const auto upward=renderer.render(volume,below);
        const auto& m=below.viewProjection;
        const float depth=(m[2]+8*m[6]+m[10]+m[14])/(m[3]+8*m[7]+m[11]+m[15]);
        require(upward.objectIds[centre]&&close(upward.depth[centre],depth,2.e-6f)&&!upward.solidUploadBytes,
                "GPU missed the upper stratum or re-uploaded unchanged pages");
    }
    {
        // Cross multiple empty bricks in both directions, including a run
        // longer than the five-bit distance encoded in a directory entry.
        NativeEarthTile tile;
        tile.width=tile.height=1;
        tile.layout=NativeEarthHeightLayout::CellCenters;
        tile.occupiedStepM=1.;
        tile.columnOffsets={0,2};
        tile.occupiedRuns={{0,1},{640,641}};
        tile.heights={641};
        const auto volume=detail::earthVolume(tile,{0,0,0},2.f,2.f);
        require(volume&&volume->pages.size()==81,"wide terrain gap fixture");
        NativeVoxelScene scene;
        scene.solids.push_back(*volume);
        scene.solids.front().object="earth/interval-wide";
        for(float h:{1.f,640.f}) {
            auto camera=nativePerspectiveView({1,320,1},{1,h,1},{0,0,1},.65f,1.f,10.f,800.f);
            camera.layer=NativeVoxelLayer::BaseColor;
            const auto frame=renderer.render(scene,camera);
            const auto& m=camera.viewProjection;
            const float depth=(m[2]+h*m[6]+m[10]+m[14])/(m[3]+h*m[7]+m[11]+m[15]);
            require(frame.objectIds[centre]&&close(frame.depth[centre],depth,2.e-6f),
                    "vacant brick skip missed the first surface after a long gap");
        }
    }
    const auto detailsPath=directory/"bounded-surfaces.vxdraw";
    const auto published=boundedSurfaces();
    writeNativeVoxelScene(detailsPath,published);
    const auto details=readNativeVoxelScene(detailsPath);
    require(details.solids.front().pages.front()->displayCells==published.solids.front().pages.front()->displayCells,
        "surface layers and masks must survive a native archive roundtrip");
    for(const auto [x,expected]:std::array{std::pair{.21f,2.7f},std::pair{.43f,2.35f},std::pair{.56f,0.f}}) {
        auto camera=nativePerspectiveView({x,.5f,-2},{x,.5f,0},.8f,1.f,.1f,100.f);
        camera.layer=NativeVoxelLayer::BaseColor;
        const auto frame=renderer.render(details,camera);
        if(expected==0.f)require(frame.objectIds[centre]==0,"GPU footprint must retain the gap inside the cell");
        else {
            const auto& clip=camera.viewProjection;
            const float z=expected-2.f;
            const float depth=(clip[2]*x+clip[6]*.5f+clip[10]*z+clip[14])/
                (clip[3]*x+clip[7]*.5f+clip[11]*z+clip[15]);
            require(frame.objectIds[centre]!=0&&close(frame.depth[centre],depth,2.e-6f),
                "GPU bounded layer must agree with CPU projected hit");
        }
    }

    auto sparseDetails=details;
    auto& sparseSolid=sparseDetails.solids.front();
    sparseSolid.dimensions={9,5,1};
    auto upperPage=std::make_shared<NativeSolidPage>(*sparseSolid.pages.front());
    // The occupied secondary word follows a live cell in the first word,
    // exercising both the compact mask lookup and its per-word prefix.
    constexpr uint32_t upperCell=4*NativeSolidPage::edge;
    upperPage->cells[upperCell]=upperPage->cells.front();
    upperPage->cells[upperCell].rgba=orange;
    upperPage->displayCells[upperCell]=upperPage->displayCells.front();
    const auto upperPatch=std::bit_cast<NativeSolidDisplayPatch>(upperPage->displayCells[upperCell]);
    upperPage->displayCells[upperPatch.firstLayer].rgba=blue;
    upperPage->displayCells.front()={};
    sparseSolid.pages.push_back(upperPage);
    for(const auto [x,y]:std::array{std::pair{.43f,.5f},std::pair{8.43f,4.5f}}) {
        auto camera=nativePerspectiveView({x,y,-2},{x,y,0},.8f,1.f,.1f,100.f);
        camera.layer=NativeVoxelLayer::BaseColor;
        renderer.render(sparseDetails,camera);
        const auto dense=renderer.render(sparseDetails,camera);
        require(dense.solidWorkingSetBytes>pageBytes&&dense.objectIds[centre]!=0,
            "dense reference must exercise an additional bounded surface");
        camera.solidPageBudgetBytes=pageBytes;
        renderer.render(sparseDetails,camera);
        const auto compact=renderer.render(sparseDetails,camera);
        require(compact.solidInstances==1&&compact.solidFallbackObjects.empty()&&compact.solidWorkingSetBytes==pageBytes,
            "two distinct sparse bricks should share one GPU storage slot");
        require(compact.rgba==dense.rgba&&compact.depth==dense.depth&&compact.objectIds==dense.objectIds&&compact.motion==dense.motion,
            "packed sparse bricks changed color, depth, object identity, or motion");
        const auto hit=nativeQuerySolid(sparseDetails,{camera.eye,{0,0,1}});
        require(hit&&close(hit->distance,2.35f,2.e-6f),"compact fixture does not cover the closer extra layer");
        auto translated=sparseDetails;
        translated.solids.front().pose[12]+=.025f;
        const auto reused=renderer.render(translated,camera);
        require(reused.solidPagesUploaded==0&&reused.solidPagesReused==1&&
            (std::getenv("VSGRAYSIM_NATIVE_REFERENCE_SOLID_DIRECTORY")||reused.solidDirectoryReused)&&
            reused.motion[4*centre+3]>.5f&&std::abs(reused.motion[4*centre])>.001f,
            "moving a packed sparse solid must retain its slot, compact directory and motion");
    }
    instanceHierarchyGpu(renderer,centre);
    movingSurfaceColor(renderer,centre);
    {
        auto room=structure();
        room.solids.front().dimensions[0]=32;
        room.solids.front().pages.resize(4);
        auto eye=nativePerspectiveView({2,2.75f,2},{3,2.75f,2},.8f,1.f,.1f,100.f);
        eye.layer=NativeVoxelLayer::Indirect;
        eye.sunlight={}; eye.skyLight={};
        const auto entering=renderer.render(room,eye);
        const auto stable=renderer.render(room,eye);
        require(entering.solidProbeRefreshed>=256 && stable.solidProbeRefreshed<=48 &&
                stable.solidUploadBytes==0, "near lighting bank did not initialize and reuse its cells");
        appendNativeLights(eye,room,{&bulb,1});
        const auto switched=renderer.render(room,eye);
        require(switched.solidProbeRefreshed>=256 && switched.solidUploadBytes==0,
                "lamp change did not refresh near probes independently of geometry");
        require(switched.rgba[4*centre+2]>stable.rgba[4*centre+2]+.0001f,
                "interior lamp produced no indirect radiance on the visible wall");
        auto far=nativePerspectiveView({-5,2.75f,2},{3,2.75f,2},.8f,1.f,.1f,100.f);
        far.layer=NativeVoxelLayer::Combined;
        const auto outside=renderer.render(room,far);
        const auto returned=renderer.render(room,eye);
        require(outside.solidProbeRefreshed<=48 &&
                returned.solidProbeRefreshed+returned.sharedSolidProbes>=256 &&
                returned.depth==switched.depth && returned.objectIds==switched.objectIds &&
                std::abs(returned.rgba[4*centre+2]-switched.rgba[4*centre+2])<.0001f,
                "near lighting bank did not restore identical transport on reentry");
    }
    std::cout<<"GPU section fixtures on "<<renderer.deviceName()<<" GPU ms "
             <<exterior.gpuMs<<' '<<sectioned.gpuMs<<' '<<cavity.gpuMs<<'\n';
    std::cout<<"GPU page budget fixture bytes initial/grown/limited/released "
             <<exterior.solidPoolBytes<<' '<<expanded.solidPoolBytes<<' '<<limited.solidPoolBytes
             <<' '<<released.solidPoolBytes<<" peak "<<expanded.solidPoolPeakBytes<<'\n';
}

}

int main(int argc,char** argv) {
    try {
        require(argc==1 || argc==2,"usage: sim_native_voxel_query_tests [GPU_CAPTURE_DIR]");
        if(argc==2&&std::string_view(argv[1])=="--sharded")return shardedResidency();
        if(argc==2&&std::string_view(argv[1])=="--dynamic-ipc")return dynamicIpc();
        partitionPackets();
        publishedTextureIdentity();
        hierarchyTopology();
        cpu();
        emissionArchive();
        if (argc==2) gpu(argv[1]);
        std::cout<<"PASS native voxel reference query\n";
        return 0;
    } catch (const std::exception& error) {
        const std::string_view message=error.what();
        if(argc==2&&(message.find("no Vulkan 1.2 graphics/compute adapter")!=message.npos||
                    message.find("create voxel Vulkan instance (VkResult -9)")!=message.npos)) {
            std::cout<<message<<'\n';
            return 77;
        }
        std::cerr<<message<<'\n';
        return 1;
    }
}
