#include "NativeAssetPages.h"
#include "NativeSolidCompiler.h"
#include "../../src/earth/NativeModelBake.h"

namespace vsgraysim::earth {
render::NativeVoxelScene publishSolidModel(const std::filesystem::path& path,const VoxelModelConfig& config) {
    auto options=config;
    options.sourceSurface=true;
    const auto bake=bakeNativeFile(path.string(),options);
    if(!bake.appearance||!bake.appearance->detailed())
        throw std::runtime_error("model has no clipped surface patches");
    const auto& chart=*bake.appearance;

    // Fan indices only. Read the original clipped corners in place and drop
    // the chart after publication. No scene nodes or duplicate vertex buffer.
    std::vector<uint32_t> owners;
    std::vector<std::pair<uint32_t,uint32_t>> fans;
    for(uint32_t i=0;i<chart.patches.size();++i) {
        const auto& patch=chart.patches[i];
        for(uint32_t j=1;j+1<patch.vertices.size();++j) {
            owners.push_back(patch.cell);
            fans.emplace_back(i,j);
        }
    }
    const auto triangle=[&](size_t index,std::array<detail::SolidSurfaceVertex,3>& out) {
        const auto [patch,j]=fans[index];
        const auto& vertices=chart.patches[patch].vertices;
        const std::array corners{0u,j,j+1};
        for(size_t k=0;k<3;++k) {
            const auto& v=vertices[corners[k]];
            out[k]={v.position,glm::dvec3(v.normal),glm::dvec2(v.uv)};
        }
        return true;
    };
    bool blend=false;
    for(size_t i=3;i<chart.mr_rgba.size();i+=4)if(chart.mr_rgba[i]<255){blend=true;break;}
    const detail::SolidPageSource source{bake.occupied,chart.rgba,chart.normal_rgba,chart.mr_rgba,
        chart.emissive_rgba,chart.width,chart.height,chart.hdrEmission,blend,true,owners,triangle,
        bake.origin,bake.cellSize,1,{1,1,1,1},true,true,false,{}};
    const detail::SolidGrid grid({bake.nx,bake.ny,bake.nz});
    render::NativeVoxelScene scene;
    scene.revision=scene.contentRevision=1;
    // Unplaced assets use a zero-longitude preview frame. Real scenes supply
    // their own anchor and UTC when composing the object into the world.
    scene.weather.utcHours=10.;
    auto& solid=scene.solids.emplace_back();
    solid.object=path.stem().string();
    solid.origin={float(bake.origin.x),float(bake.origin.y),float(bake.origin.z)};
    solid.dimensions={uint32_t(bake.nx),uint32_t(bake.ny),uint32_t(bake.nz)};
    solid.cellSize=float(bake.cellSize);
    solid.pages.resize(grid.pages());
    detail::compileSolidPages(source,grid,std::vector<bool>(grid.pages(),true),nullptr,solid);
    render::validateNativeVoxelScene(scene);
    return scene;
}
}
