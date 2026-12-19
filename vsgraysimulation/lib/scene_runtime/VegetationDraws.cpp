#include <vsgraysim/vegetation_runtime/VegetationRuntime.h>
#include <vsgraysim/scene_runtime/VegetationDraws.h>
#include <vsgraysim/scene_runtime/ProjectedBounds.h>
#include <vsgraysim/render/NativeFoliage.h>
#include <stdexcept>

namespace vsgraysim::render {
void NativeVegetationBatch::append(const NativePlantCover& tile,const std::string& object,uint32_t albedo,
        uint32_t boundary,const std::shared_ptr<const NativeTexturePage>& turf) {
    if(!tile.vegetation||tile.vegetationPatches.size()!=tile.turfPatches.size()||
       tile.shrubPatches.size()!=tile.turfPatches.size()||
       !(tile.vegetationBounds[0]<tile.vegetationBounds[2]&&tile.vegetationBounds[1]<tile.vegetationBounds[3]))
        throw std::invalid_argument("incomplete vegetation cover");
    const auto admitVegetation=[&](size_t tier) {
        if(vegetationGeometry[tier]==UINT32_MAX) {
            vegetationGeometry[tier]=uint32_t(frame.geometry.size());
            frame.geometry.push_back(nativeVegetationPages()[tier]);
        }
        return vegetationGeometry[tier];
    };
    const auto& b=tile.vegetationBounds;
    const auto& h=tile.vegetationHeight;
    uint32_t atlas=UINT32_MAX;
    for(size_t i=0;i<tile.vegetationPatches.size();++i) {
        const auto& p=tile.vegetationPatches[i];
        const NativeVec3 low{p[0]-.60f,p[4],p[1]-.60f};
        const NativeVec3 high{p[0]+p[2]+.60f,p[5],p[1]+p[3]+.60f};
        float distanceSq=0;
        for(size_t axis=0;axis<3;++axis) {
            const auto delta=view.eye[axis]-std::clamp(view.eye[axis],low[axis],high[axis]);
            distanceSq+=delta*delta;
        }
        const auto lod=vegetation::select(distanceSq,tile.turfPatches[i],tile.shrubPatches[i]);
        if(!(lod.blades||lod.turf||lod.shrub)||
           projectedCoverage(low,high,1.f,view.viewProjection,width,height).priority<1.f)continue;
        if(atlas==UINT32_MAX) {
            atlas=uint32_t(frame.textures.size());
            frame.textures.push_back(tile.vegetation);
        }
        NativeSurfaceDraw draw;
        draw.object=object+"/vegetation/"+std::to_string(i);
        if(tile.structuredShrubs)draw.detail=NativeSurfaceDraw::Detail::Understory;
        draw.texture=albedo;
        draw.normalTexture=atlas;
        if(boundary!=UINT32_MAX) {
            draw.surfaceTexture=boundary;
            draw.groundBoundary=true;
        }
        draw.pose={p[2],0,0,0, 0,h[1]-h[0],0,0, 0,0,p[3],0, p[0],h[0],p[1],1};
        draw.vegetationUv=std::array{(p[0]-b[0])/(b[2]-b[0]),(p[1]-b[1])/(b[3]-b[1]),
                                     p[2]/(b[2]-b[0]),p[3]/(b[3]-b[1])};
        draw.surface={1.f,.95f,0.f,0.f};
        const auto appendCanopy=[&](size_t type,std::string_view suffix) {
            auto canopy=draw;
            canopy.object+=suffix;
            canopy.geometry=admitVegetation(type);
            canopy.surface[3]=.10f;
            if(type==5) {
                if(turfTexture==UINT32_MAX) {
                    turfTexture=uint32_t(frame.textures.size());
                    frame.textures.push_back(turf?turf:nativeTurfTexture());
                }
                canopy.emissiveTexture=turfTexture;
            }
            frame.draws.push_back(std::move(canopy));
        };
        if(lod.shrub)appendCanopy(4,"/shrub-canopy");
        if(lod.turf)appendCanopy(5,"/grass-canopy");
        if(lod.sprays) {
            auto sprays=draw;
            sprays.object+="/shrub-sprays";
            sprays.geometry=admitVegetation(6);
            frame.draws.push_back(std::move(sprays));
        }
        if(lod.blades) {
            draw.geometry=admitVegetation(lod.level);
            frame.draws.push_back(std::move(draw));
        }
    }
}
}
