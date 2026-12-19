#include <vsgraysim/layer1_scene/TerrainSystem.h>
#include <cmath>
#include <stdexcept>

int main() {
    using namespace vsgraysim;
    auto check=[](bool ok,const char* message){ if(!ok) throw std::runtime_error(message); };
    TerrainSystem terrain(17,16.,20.);
    auto validate=[&] {
        const auto& land=terrain.terrainSurface();
        const auto& water=terrain.waterSurface();
        const size_t n=terrain.grid();
        check(land.vertexCount==n*n && land.indexCount==6*(n-1)*(n-1),"grid topology");
        for(const auto* mesh:{&land,&water}) {
            check(mesh->rgba.size()==TerrainSystem::textureSize*TerrainSystem::textureSize,"color texture");
            for(size_t i=0;i<mesh->indexCount;++i) check(mesh->indices[i]<mesh->vertexCount,"out-of-range index");
            for(size_t i=0;i<mesh->vertexCount;++i)
                check(std::abs(glm::length(mesh->normals[i])-1.f)<1.e-5f,"surface normal");
        }
    };
    terrain.generate(TerrainType::Flat);
    terrain.setWaterLevel(terrain.heightAtWorld(8.,8.)+.01);
    validate();
    const auto before=terrain.heightsData();
    const auto wet=terrain.waterSurface().indexCount;
    const auto revision=terrain.terrainSurface().geometryRevision;
    terrain.applyBrush(8.,8.,BrushMode::Raise,3.,2.);
    terrain.touch();
    terrain.flushPending();
    validate();
    check(terrain.terrainSurface().geometryRevision>revision,"edit not published");
    check(terrain.waterSurface().indexCount<wet,"stale shoreline");
    check(terrain.terrainSurface().normals[8*17+7].y<1.f,"stale brush normals");
    check(terrain.terrainSurface().positions[8*17+8].y==float(terrain.heightAtWorld(8.,8.)),"stale elevation");
    double x=0,z=0;
    check(terrain.pick({8.,100.,8.},{0.,-1.,0.},x,z) && x==8. && z==8.,"height query");
    check(terrain.setHeightsData(before) && terrain.waterSurface().indexCount==wet,"undo");
    terrain.setGrid(33);
    terrain.generate(TerrainType::Mountains);
    validate();
}
