#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/earth/VoxelTerrainQueries.h>
#include <vsgraysim/render/NativeVoxelQuery.h>
#include "../src/earth/VoxelSensorMaterials.h"
#include "../src/earth/VoxelTerrain.h"
#include "../src/earth/NativeModelBake.h"
#include "../lib/voxel_assets/NativeAssetPages.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace vsgraysim::earth;
using namespace vsgraysim::render;
using nlohmann::json;
namespace fs = std::filesystem;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct TempDirectory {
    fs::path path = fs::temp_directory_path() /
        ("native-solid-subdivision-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDirectory() { fs::create_directory(path); }
    ~TempDirectory() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

json wedgeScene(const fs::path& file,bool foliage=false) {
    std::ofstream mesh(file);
    // The sloping roof crosses both coarse and fine cell boundaries.
    const auto high=foliage?".78":".69";
    mesh << "mtllib roof.mtl\nv 0 .31 0\nv 1 " << high << " 0\nv 1 " << high << " 1\nv 0 .31 1\n"
            "v 0 -.27 0\nv 1 -.27 0\nv 1 -.27 1\nv 0 -.27 1\n"
            "vt .02 .02\nvt .98 .02\nvt .98 .98\nvt .02 .98\nusemtl paint\n"
            "f 1/1 4/4 3/3 2/2\nf 5 6 7 8\nf 1 2 6 5\nf 4 8 7 3\nf 1 5 8 4\nf 2 3 7 6\n";
    mesh.close();
    require(bool(mesh), "could not write the solid publication fixture");
    std::ofstream(file.parent_path() / "roof.mtl") << "newmtl paint\nKd 1 1 1\nmap_Kd roof.ppm\n";
    std::ofstream texture(file.parent_path() / "roof.ppm", std::ios::binary);
    if(foliage) {
        texture << "P6\n64 64\n255\n";
        for(int y=0;y<64;++y)for(int x=0;x<64;++x) {
            const std::array<uint8_t,3> leaf=((x+y/6)/3)%2?
                std::array<uint8_t,3>{75,195,39}:std::array<uint8_t,3>{15,65,10};
            texture.write(reinterpret_cast<const char*>(leaf.data()),leaf.size());
        }
    } else {
        const std::array<uint8_t,12> texels{240,15,30,10,20,200,240,15,30,10,20,200};
        texture << "P6\n2 2\n255\n";
        texture.write(reinterpret_cast<const char*>(texels.data()),texels.size());
    }
    texture.close();
    require(bool(texture), "could not write the clipped roof texture");
    const json palette = json::array({{{"temperature_k", 295}}, {{"temperature_k", 330}}});
    const json region = {{"min_m", {0., 0., 0.}}, {"max_m", {.49, .5, 1.}}, {"material", 1}};
    const json object = {{"id", "roof"}, {"role", "target"},
        {"source", {{"type", "mesh"}, {"path", file.string()}, {"voxel_size_m", .25},
                    {"surface_detail", "source_clipped"}}},
        {"sensor_materials", {{"palette", palette}, {"regions", json::array({region})}}},
        {"physics", {{"motion", "prescribed"}}}, {"velocity_mps", {1.25, 0., 0.}}};
    return {{"format", "voxel-scene-v1"}, {"fixed_step_seconds", .02}, {"objects", json::array({object})}};
}

void testLocalDisplayRegion() {
    TempDirectory assets;
    auto spec = wedgeScene(assets.path / "roof.obj");
    auto& object = spec["objects"][0];
    object["visual_voxel_subdivision"] = 2;
    object["visual_detail_region"] = {{"min_m",{.5,-2.,-2.}},{"max_m",{2.,2.,2.}},{"subdivision",4}};
    auto runtime = VoxelScene::load(spec);
    NativeVoxelPublication publication;
    const auto first = publication.update(runtime->snapshot());
    require(first.solids.size()==2 && first.solids[0].object=="roof" && first.solids[1].object=="roof" &&
            first.solids[0].cellSize==.125f && first.solids[1].cellSize==.0625f,
            "expected two local display grids under the same object");
    const auto origin=first.solids[0].origin[0];
    const auto boundary=origin+.25f*std::ceil((.5f-origin)/.25f-.5f);
    for (int i=0;i<100;++i) {
        const float x=(i+.5f)*.01f;
        for (size_t level=0;level<2;++level) {
            NativeVoxelScene part;
            part.solids.push_back(first.solids[level]);
            const auto hit=nativeQuerySolid(part,{{x,3.f,.41f},{0.f,-1.f,0.f}});
            require(bool(hit)==(level==size_t(x>=boundary)), "seam gap or an overlapping owner cell");
            if (hit) require(std::abs(hit->distance-(3.f-(.31f+.38f*x)))<.006f,
                             "local display grid displaced the clipped surface");
        }
    }
    runtime->setPaused(false);
    runtime->advanceTo(.12);
    const auto moved=runtime->snapshot();
    const auto& next=publication.update(moved);
    require(next.solids.size()==2 && next.solids[0].pose!=first.solids[0].pose &&
            next.solids[0].pose==next.solids[1].pose && publication.stats().solidPagesBuilt==0 &&
            next.solids[0].pages==first.solids[0].pages && next.solids[1].pages==first.solids[1].pages,
            "pose change lost a detail grid or rebuilt surface pages");
    const auto& section=publication.update(moved,"roof");
    require(section.solids.size()==1 && section.solids.front().cellSize==.25f,
            "physical section retained a visual detail grid");
    const auto sectionPose=section.solids.front().pose;
    require(publication.update(moved).solids.size()==2,"closing a section did not restore both grids");
    auto restored=VoxelScene::load(runtime->checkpoint());
    NativeVoxelPublication afterReload;
    const auto& resumed=afterReload.update(restored->snapshot());
    require(resumed.solids.size()==2 && resumed.solids.front().cellSize==.125f &&
            resumed.solids.back().cellSize==.0625f && resumed.solids.front().pose==resumed.solids.back().pose &&
            resumed.solids.front().pose==sectionPose,
            "checkpoint recovery changed the local detail split or pose");
    require(first.solids[1].dimensions[0]<first.solids[0].dimensions[0]*2 &&
            first.solids[1].origin[0]>first.solids[0].origin[0],"detail retained the full parent directory");
    auto multiple=spec;
    auto& asset=multiple["objects"][0];
    asset.erase("visual_detail_region");
    asset["visual_detail_regions"]=json::array({
        {{"min_m",{-.5,-2.,-2.}},{"max_m",{.25,2.,2.}},{"subdivision",4}},
        {{"min_m",{.75,-2.,-2.}},{"max_m",{2.,2.,2.}},{"subdivision",16}}});
    auto body=VoxelScene::load(multiple);
    NativeVoxelPublication local;
    const auto snapshot=body->snapshot();
    const auto grids=local.update(snapshot);
    require(grids.solids.size()==3&&grids.solids.back().cellSize==.015625f,
            "missing compact 16x subgrid");
    const auto file=assets.path/"detail.vxdraw";
    writeNativeVoxelScene(file,grids);
    const auto decoded=readNativeVoxelScene(file);
    for(int i=0;i<99;++i) {
        const float x=(i+.37f)/99.f;
        const auto hit=nativeQuerySolid(decoded,{{x,3.f,.41f},{0.f,-1.f,0.f}});
        require(hit&&std::abs(hit->distance-(3.f-(.31f+.38f*x)))<.006f,
                "multiple local grids changed the archive surface or lost a seam");
    }
    require(local.update(snapshot,"roof").solids.size()==1&&
            local.update(snapshot,"roof").solids.front().cellSize==.25f,
            "multiple detail grids modified physical sections");
    asset["visual_detail_regions"][1]["min_m"][0]=0.;
    bool overlapRejected=false;
    try {(void)VoxelScene::load(multiple);} catch(const std::runtime_error& e) {
        overlapRejected=std::string_view(e.what()).find("overlapping")!=std::string_view::npos;
    }
    require(overlapRejected,"two regions accepted the same physical owner");
    object["visual_detail_region"]["subdivision"]=2;
    bool rejected=false;
    try { (void)VoxelScene::load(spec); } catch(const std::runtime_error& e) {
        rejected=std::string_view(e.what()).find("visual_detail_region")!=std::string_view::npos;
    }
    require(rejected,"accepted a detail region no finer than the base grid");
}

void testDisplaySubdivision(uint32_t factor) {
    TempDirectory assets;
    auto source = wedgeScene(assets.path / "roof.obj");
    const auto coarse = VoxelScene::load(source);
    source["objects"][0]["visual_voxel_subdivision"] = factor;
    auto detailed = VoxelScene::load(source);
    const auto initial = detailed->snapshot();
    const auto& canonical = initial->objects.at("roof");
    const auto& original = coarse->snapshot()->objects.at("roof");
    require(canonical.volume->encodeVolume() == original.volume->encodeVolume() &&
        canonical.pose(initial->tick, initial->fixedStep) == original.pose(initial->tick, initial->fixedStep),
        "display subdivision changed imported physical state");
    require(canonical.sensorMaterials && original.sensorMaterials &&
        canonical.sensorMaterials->encode() == original.sensorMaterials->encode(),
        "display subdivision changed the sensor material chart");
    const auto payload = detailed->checkpoint();

    NativeVoxelPublication publication;
    const auto& first = publication.update(initial);
    require(first.solids.size() == 1 && first.solids[0].object == "roof",
        "display subdivision did not automatically select the native target");
    const auto& solid = first.solids[0];
    require(std::abs(solid.cellSize * factor - canonical.volume->resolution_m) < 1.e-7,
        "display pitch does not match the requested subdivision");
    for (size_t axis = 0; axis < 3; ++axis)
        require(solid.dimensions[axis] == factor * uint32_t(canonical.volume->dimensions()[axis]),
            "display grid dimensions do not cover the physical grid");

    const auto probeRoof = [&](float x, float z) {
        const auto hit = nativeQuerySolid(first, {{x, 3.f, z}, {0.f, -1.f, 0.f}});
        require(hit && std::abs(hit->distance - (3.f - (.31f + .38f * x))) < .006f,
            "fine clipping left a gap or displaced the authored roof");
        return hit->cell.rgba;
    };
    // Probe both sides of every plane crossing the roof interior, including
    // the splits introduced between the display lattices.
    for (size_t axis = 0; axis < 3; ++axis) {
        for (uint32_t part = 1; part < solid.dimensions[axis]; ++part) {
            const float boundary = solid.origin[axis] + part * solid.cellSize;
            const float roofCoordinate = axis == 1 ? (boundary - .31f) / .38f : boundary;
            const float offset = solid.cellSize * .035f;
            if (roofCoordinate < offset || roofCoordinate > 1.f - offset) continue;
            for (float coordinate : {roofCoordinate - offset, roofCoordinate + offset}) {
                if (axis == 2) probeRoof(.34f, coordinate);
                else probeRoof(coordinate, .41f);
            }
        }
    }
    const uint32_t red = probeRoof(.1f, .41f), blue = probeRoof(.9f, .41f);
    const auto blueChannel = [](uint32_t rgba) { return (rgba >> 16u) & 255u; };
    require((red & 255u) > blueChannel(red) && (blue & 255u) < blueChannel(blue),
        "subdivision lost the authored UV mapping");
    require(detailed->checkpoint() == payload, "preparing display pages modified the checkpoint");

    const auto previousPose = solid.pose;
    const auto previousPages = solid.pages;
    detailed->setPaused(false);
    detailed->advanceTo(.12);
    const auto moved = detailed->snapshot();
    const auto& movedObject = moved->objects.at("roof");
    require(movedObject.volume == canonical.volume && movedObject.collision == canonical.collision &&
        movedObject.sensorMaterials == canonical.sensorMaterials && moved->contentRevision == initial->contentRevision,
        "pose advance changed canonical occupancy, collision or sensor materials");
    const auto& next = publication.update(moved);
    require(next.solids.size() == 1 && next.solids[0].pose != previousPose &&
        next.solids[0].pages == previousPages && publication.stats().solidPagesBuilt == 0,
        "pose-only publication replaced fine display pages");

    fs::remove(assets.path / "roof.obj");
    fs::remove(assets.path / "roof.mtl");
    fs::remove(assets.path / "roof.ppm");
    auto restored = VoxelScene::load(detailed->checkpoint());
    NativeVoxelPublication restoredPublication;
    const auto& resumed = restoredPublication.update(restored->snapshot());
    require(resumed.solids.size() == 1 && resumed.solids[0].cellSize == next.solids[0].cellSize &&
        resumed.solids[0].pose == next.solids[0].pose && restored->checkpoint() == detailed->checkpoint(),
        "checkpoint recovery lost the fine display setting or altered physical state");

    const auto& section = publication.update(moved, "roof");
    require(section.solids.size() == 1 &&
        std::abs(section.solids[0].cellSize - canonical.volume->resolution_m) < 1.e-7,
        "section publication did not retain the canonical voxel grid");
    require(publication.update(moved).solids[0].cellSize == resumed.solids[0].cellSize,
        "closing a section retained the coarse display pages");
}

void testUnsupportedSubdivision() {
    TempDirectory assets;
    auto source = wedgeScene(assets.path / "roof.obj");
    for (uint32_t factor : {0u, 3u, 5u, 9u}) {
        source["objects"][0]["visual_voxel_subdivision"] = factor;
        try {
            VoxelScene::load(source);
        } catch (const std::runtime_error& error) {
            require(std::string_view(error.what()).find("visual voxel subdivision") != std::string_view::npos,
                "invalid subdivision failed for an unrelated reason");
            continue;
        }
        throw std::runtime_error("invalid display subdivision was accepted");
    }
}

void testTerrainHeightBatch() {
    std::vector<TerrainHeightProbe> probes{{.5,.5,12.},{5.,5.,12.}};
    require(!sampleVoxelTerrainHeights(VoxelSceneSnapshot{},probes)&&!probes[0].height,
            "empty scene retained a stale height");
    const auto layer=[](const char* id,int y) {
        return json{{"id",id},{"role","terrain"},{"source",{{"type","box"},{"origin_m",{0,y,0}},
            {"dimensions",{2,1,2}},{"cell_size_m",1}}},{"physics",{{"motion","static"}}}};
    };
    const auto world=VoxelScene::load({{"format","voxel-scene-v1"},{"fixed_step_seconds",.02},
                                       {"objects",json::array({layer("base",0),layer("top",2)})}});
    require(sampleVoxelTerrainHeights(*world->snapshot(),probes)&&probes[0].height&&
            std::abs(*probes[0].height-3.)<1.e-6&&!probes[1].height,
            "terrain batch missed upper surface or fabricated coverage");
}

void testStandaloneSolidParity() {
    TempDirectory assets;
    const auto path=assets.path/"roof.obj";
    auto source=wedgeScene(path);
    source["objects"][0]["visual_surface_texels"]=true;
    const auto runtime=VoxelScene::load(source);
    NativeVoxelPublication publication;
    const auto& live=publication.update(runtime->snapshot(),"roof").solids.at(0);
    VoxelModelConfig config;
    config.voxelSize=.25;
    const auto archive=publishSolidModel(path,config);
    const auto& standalone=archive.solids.at(0);
    require(live.dimensions==standalone.dimensions && live.cellSize==standalone.cellSize &&
            live.origin==standalone.origin && live.pages.size()==standalone.pages.size(),
            "standalone and runtime solid grids disagree");
    for(size_t i=0;i<live.pages.size();++i) {
        const auto& a=live.pages[i];
        const auto& b=standalone.pages[i];
        require(bool(a)==bool(b) && (!a || (a->cells==b->cells && a->displayCells==b->displayCells)),
                "standalone and runtime voxel contour or material mismatch");
    }
    require(bool(live.surfaceTexels)==bool(standalone.surfaceTexels) &&
            (!live.surfaceTexels || *live.surfaceTexels==*standalone.surfaceTexels),
            "standalone and runtime texture chart mismatch");
}

void testSurfaceTexels() {
    TempDirectory assets;
    auto source=wedgeScene(assets.path/"roof.obj");
    source["objects"][0]["visual_voxel_subdivision"]=2;
    const auto baseline=VoxelScene::load(source);
    source["objects"][0]["visual_surface_texels"]=true;
    auto runtime=VoxelScene::load(source);
    const auto initial=runtime->snapshot();
    require(initial->objects.at("roof").volume->encodeVolume()==
        baseline->snapshot()->objects.at("roof").volume->encodeVolume(),
        "textured display changed the physical voxel volume");

    NativeVoxelPublication plainPublication,texturedPublication;
    const auto& plain=plainPublication.update(baseline->snapshot());
    const auto& textured=texturedPublication.update(initial);
    require(!plain.solids.at(0).surfaceTexels,"default rendering allocated detailed texels");
    const auto atlas=textured.solids.at(0).surfaceTexels;
    require(atlas&&!atlas->empty()&&atlas->size()%NativeSolidInstance::texelsPerTile==0,
        "opt-in rendering did not publish textured tiles");
    constexpr uint32_t colorPatch=NativeSolidCell::ColorPatch<<24u;
    float texturedX=0.f;
    for(float x:{.31f,.36f,.43f,.51f,.57f,.63f,.69f}) {
        const NativeVoxelQueryRay ray{{x,3.f,.41f},{0.f,-1.f,0.f}};
        const auto before=nativeQuerySolid(plain,ray),after=nativeQuerySolid(textured,ray);
        require(before&&after&&std::abs(before->distance-after->distance)<1.e-7f&&
            before->cell.rgba==after->cell.rgba,"textured display displaced the contour or its fallback color");
        if(!(after->cell.surface&colorPatch))continue;
        require((after->cell.normal>>24u)==1u&&after->cell.emission>0,
            "textured roof lost the Y-axis projection or the tile index");
        const auto offset=size_t(after->cell.emission-1u)*NativeSolidInstance::texelsPerTile;
        require(offset+NativeSolidInstance::texelsPerTile<=atlas->size(),"textured roof tile index is out of bounds");
        const auto near=atlas->at(offset),far=atlas->at(offset+12u);
        if((near&255u)>(far&255u)&&((near>>16u)&255u)<((far>>16u)&255u))texturedX=x;
    }
    require(texturedX>0.f,"textured roof lost the authored color gradient along the X axis");

    const auto archive=assets.path/"textured.vxdraw";
    writeNativeVoxelScene(archive,textured);
    const auto restored=readNativeVoxelScene(archive);
    const auto saved=restored.solids.at(0).surfaceTexels;
    require(saved&&*saved==*atlas,"native archive lost the textured tiles");
    runtime->setPaused(false);
    runtime->advanceTo(.12);
    const auto& moved=texturedPublication.update(runtime->snapshot());
    require(moved.solids.at(0).surfaceTexels==atlas&&texturedPublication.stats().solidPagesBuilt==0,
        "moving an instance rebuilt its textured tiles");

    source["objects"][0]["visual_paint"]=json::array({{{"min_m",{-1.,-1.,-1.}},{"max_m",{2.,2.,2.}},
        {"color_srgb",{.3,.8,.2}},{"roughness",.7},{"metalness",0.}}});
    const auto painted=VoxelScene::load(source);
    NativeVoxelPublication paintPublication;
    const auto& paintedScene=paintPublication.update(painted->snapshot());
    const auto hit=nativeQuerySolid(paintedScene,{{texturedX,3.f,.41f},{0.f,-1.f,0.f}});
    require(hit&&!(hit->cell.surface&colorPatch)&&hit->cell.emission==0,
        "painted roof retained the source color tile or interpreted its index as emission");
}

void testFineSurfaceTexels(bool interior=false) {
    TempDirectory assets;
    auto source=wedgeScene(assets.path/"roof.obj",true);
    if(interior) {
        std::ofstream trim(assets.path/"roof.ppm",std::ios::binary);
        trim<<"P6\n64 64\n255\n";
        for(int y=0;y<64;++y)for(int x=0;x<64;++x) {
            const char v=static_cast<char>((x/2+y/3)%2?230:18);
            trim.put(v).put(v).put(v);
        }
    }
    source["objects"][0]["visual_voxel_subdivision"]=2;
    source["objects"][0]["visual_surface_texels"]=true;
    const auto coarse=VoxelScene::load(source);
    source["objects"][0]["visual_surface_fine_texels"]=true;
    const auto fine=VoxelScene::load(source);
    require(coarse->snapshot()->objects.at("roof").volume->encodeVolume()==
        fine->snapshot()->objects.at("roof").volume->encodeVolume(),"fine color displaced physical voxels");
    NativeVoxelPublication coarsePublication,finePublication;
    const auto& old=coarsePublication.update(coarse->snapshot());
    const auto& scene=finePublication.update(fine->snapshot());
    const auto& solid=scene.solids.at(0);
    constexpr auto colorPatch=NativeSolidCell::ColorPatch<<24u;
    size_t fineCharts=0;
    for(size_t pageIndex=0;pageIndex<solid.pages.size();++pageIndex) {
        const auto& page=solid.pages[pageIndex];
        if(!page)continue;
        const auto& before=*old.solids.at(0).pages[pageIndex];
        for(size_t i=0;i<page->cells.size();++i) {
            const auto& cell=page->cells[i];
            const auto& previous=before.cells[i];
            require(cell.plane==previous.plane&&cell.rgba==previous.rgba&&
                (cell.surface&~colorPatch)==(previous.surface&~colorPatch),
                "fine color charts changed geometry or the fallback material");
            if(!(cell.surface&colorPatch)||!((cell.normal>>24u)&NativeSolidCell::colorPatchFine))continue;
            const auto start=cell.emission-1u;
            require(start%4u==0u&&size_t(start+4u)*NativeSolidInstance::texelsPerTile<=solid.surfaceTexels->size(),
                "fine color chart is misaligned or truncated");
            ++fineCharts;
        }
    }
    require(fineCharts>0,"the textured test asset did not publish a fine color chart");
    const auto archive=assets.path/"fine-color.vxdraw";
    writeNativeVoxelScene(archive,scene);
    std::ifstream stream(archive,std::ios::binary);
    std::array<char,8> signature{};
    stream.read(signature.data(),signature.size());
    require(std::string_view(signature.data(),signature.size())=="VXDRAW11",
        "fine color archive did not record its sampling format");
    const auto restored=readNativeVoxelScene(archive);
    require(*solid.surfaceTexels==*restored.solids.at(0).surfaceTexels,
        "archive round trip changed the fine source samples");
}
void testFracturePublication() {
    auto scene=VoxelScene::load(json::parse(R"({
        "format":"voxel-scene-v1","fixed_step_seconds":0.02,
        "objects":[{"id":"column","position_m":[0,0,0],
            "source":{"type":"box","dimensions":[2,6,2],"cell_size_m":1},
            "material":{"density_kg_m3":1000},
            "physics":{"motion":"static","fracture":true,"support":"base"}}],
        "events":[{"tick":1,"kind":"damage","object":"column",
            "point_m":[1,3,1],"space":"object","radius_m":1.1}]
    })"));
    NativeVoxelPublication publication(NativeVoxelPublication::Solids::AllVolumes);
    const NativeVoxelQueryRay horizontal{{.9f,3.f,-5.f},{0.f,0.f,1.f},0.f,20.f};
    const auto& intact=publication.update(scene->snapshot());
    require(nativeQuerySolid(intact,horizontal).has_value(),"intact column missing");
    const auto retained=intact.solids.at(0).pages;
    scene->setPaused(false);
    scene->advanceTo(.02);
    const auto split=scene->snapshot();
    const auto& damaged=publication.update(split);
    require(damaged.solids.size()==2 && damaged.contentRevision==split->contentRevision,
            "fracture did not publish both solid bodies");
    require(!nativeQuerySolid(damaged,horizontal) &&
            !scene->raycast({.9,3,-5},{0,0,1},20) && !scene->rigidRaycast({.9,3,-5},{0,0,1},20),
            "damaged column still occludes the gap");
    const auto fragment=split->journal.at(0).at("fragments").at(0).get<std::string>();
    for(const auto& solid:damaged.solids)
        require(solid.pages!=retained,"fracture retained an intact geometry page");
    scene->advanceTo(.4,32);
    const auto& falling=publication.update(scene->snapshot());
    require(publication.stats().solidPagesBuilt==0 && falling.tick==scene->snapshot()->tick,
            "rigid motion rebuilt fractured solid pages or used a stale pose");
    const auto hit=nativeQuerySolid(falling,{{.9f,20.f,.9f},{0.f,-1.f,0.f},0.f,30.f});
    const auto physical=scene->rigidRaycast({.9,20,.9},{0,-1,0},30);
    require(hit && physical && falling.solids.at(hit->instance).object==fragment &&
            physical->object==fragment && std::abs(physical->distance-hit->distance)<.0002,
            "native fragment picking and rigid collision disagree");
}
} // namespace

int main() try {
    testFracturePublication();
    testTerrainHeightBatch();
    testStandaloneSolidParity();
    testLocalDisplayRegion();
    testDisplaySubdivision(2);
    testDisplaySubdivision(4);
    testDisplaySubdivision(8);
    testUnsupportedSubdivision();
    testSurfaceTexels();
    testFineSurfaceTexels();
    testFineSurfaceTexels(true);
    std::cout << "2x, 4x and 8x visual coverage pass boundaries, UVs, canonical section, checkpoint and motion reuse\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
