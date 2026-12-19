#include <vsgraysim/vegetation_runtime/VegetationRuntime.h>
#include <vsgraysim/render/NativeFoliage.h>
#include <algorithm>
#include <cmath>

namespace vsgraysim::render {
namespace {
std::shared_ptr<const NativeGeometryPage> vegetationGrid(unsigned level) {
    auto page=std::make_shared<NativeGeometryPage>();
    constexpr std::array<std::array<float,2>,5> blade{{{-1,0},{1,0},{-1,.5f},{1,.5f},{0,1}}};
    constexpr std::array<std::array<float,2>,7> curved{{
        {-1,0},{1,0},{-1,.34f},{1,.34f},{-1,.72f},{1,.72f},{0,1}}};
    constexpr std::array flatIndices{0u,1u,2u,2u,1u,3u,2u,3u,4u};
    constexpr std::array curvedIndices{0u,1u,2u,2u,1u,3u,2u,3u,4u,4u,3u,5u,4u,5u,6u};
    constexpr std::array<std::array<float,2>,11> close{{
        {-1,0},{1,0},{-1,.2f},{1,.2f},{-1,.4f},{1,.4f},
        {-1,.6f},{1,.6f},{-1,.8f},{1,.8f},{0,1}}};
    constexpr std::array closeIndices{0u,1u,2u,2u,1u,3u,2u,3u,4u,4u,3u,5u,
        4u,5u,6u,6u,5u,7u,6u,7u,8u,8u,7u,9u,8u,9u,10u};
    for(auto leaf:level==4?vegetation::shrubSprays():vegetation::meadow(level)) {
        const auto append=[&](const auto& points,const auto& indices) {
            const auto first=uint32_t(page->vertices.size());
            for(auto point:points)
                page->vertices.push_back({{leaf.u,point[1],leaf.v},
                                          {point[0],float(leaf.cohort),float(leaf.member)},{}});
            for(auto index:indices)page->indices.push_back(first+index);
        };
        if(level==0)append(close,closeIndices);
        else if(leaf.curved)append(curved,curvedIndices);
        else append(blade,flatIndices);
    }
    // Bounds include the unexpanded resting template and the shader's
    // horizontal overhang. Unreferenced endpoints do not emit graphics.
    page->vertices.push_back({{-.09f,0,-.09f},{0,1,0},{}});
    page->vertices.push_back({{1.09f,1,1.09f},{0,1,0},{}});
    page->sphere=nativePageSphere(*page);
    return page;
}

std::shared_ptr<const NativeGeometryPage> vegetationCanopyGrid(float type) {
    auto page=std::make_shared<NativeGeometryPage>();
    constexpr unsigned edge=65;
    // One immutable page per cover class. Layer height is carried by
    // normal.x, while normal.z keeps the original grass/shrub discriminator.
    auto layer=[&](float fraction) {
        const auto first=uint32_t(page->vertices.size());
        for(unsigned z=0;z<edge;++z)for(unsigned x=0;x<edge;++x) {
            page->vertices.push_back({{float(x)/(edge-1),.5f,float(z)/(edge-1)},{fraction,0,type},{}});
            if(x&&z) {
                const auto corner=first+z*edge+x;
                const std::array indices{corner-edge-1,corner-edge,corner,corner-edge-1,corner,corner-1};
                page->indices.insert(page->indices.end(),indices.begin(),indices.end());
            }
        }
    };
    if(type<-1.5f)for(float h:vegetation::grassStrata)layer(h);
    else for(float h:vegetation::scrubStrata)layer(h);
    page->vertices.push_back({{0,0,0},{0,0,type},{}});
    page->vertices.push_back({{1,1,1},{0,0,type},{}});
    page->sphere=nativePageSphere(*page);
    return page;
}

std::shared_ptr<const NativeTexturePage> turfMicrostructure() {
    // A periodic material sample represents an overlapping layer of grass
    // seen at blade scale. It is generated once and shared by all turf pages.
    constexpr int edge=512;
    auto map=std::make_shared<NativeTexturePage>();
    map->width=map->height=edge;
    map->encoding=NativeTextureEncoding::Linear;
    map->rgba.resize(edge*edge*4);
    std::vector<float> height(edge*edge);
    for(int i=0;i<edge*edge;++i) {
        map->rgba[i*4]=100;
        map->rgba[i*4+1]=map->rgba[i*4+2]=128;
    }
    uint32_t seed=834761u;
    const auto random=[&]() {
        seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
        return float(seed>>8)*(1.f/16777216.f);
    };
    const auto byte=[](float v){return uint8_t(std::lround(255.f*std::clamp(v,0.f,1.f)));};
    for(unsigned blade=0;blade<13900;++blade) {
        const float x=random()*edge,y=random()*edge,a=random()*6.2831853f;
        const float c=std::cos(a),s=std::sin(a);
        const float length=6.f+29.f*random(),width=.85f+2.35f*random();
        const float lift=.14f+.66f*random(),colour=.52f+.30f*random();
        const int left=int(std::floor(std::min(x,x+c*length)-width*2));
        const int right=int(std::ceil(std::max(x,x+c*length)+width*2));
        const int bottom=int(std::floor(std::min(y,y+s*length)-width*2));
        const int top=int(std::ceil(std::max(y,y+s*length)+width*2));
        for(int py=bottom;py<=top;++py)for(int px=left;px<=right;++px) {
            const float dx=px+.5f-x,dy=py+.5f-y;
            const float t=(dx*c+dy*s)/length;
            if(t<0.f||t>=1.f)continue;
            const float across=(dy*c-dx*s)/width;
            const float side=across-.62f*t*t;
            const float taper=(.68f+.75f*t)*(1.f-t);
            const float profile=side/std::max(.02f,taper);
            if(std::abs(profile)>=1.f)continue;
            const float altitude=.19f*t+lift*(.65f+.35f*t)-.085f*profile*profile;
            const auto index=(py&(edge-1))*edge+(px&(edge-1));
            if(altitude<=height[index])continue;
            height[index]=altitude;
            auto* pixel=map->rgba.data()+index*4;
            pixel[0]=byte(colour+.165f*t-.14f*profile*profile);
            pixel[1]=byte(.5f+.22f*s*profile+.09f*c*(.5f-t));
            pixel[2]=byte(.5f-.22f*c*profile+.09f*s*(.5f-t));
            pixel[3]=byte(altitude);
        }
    }
    return map;
}

}

const NativeVegetationPages& nativeVegetationPages() {
    // C++ static initialization is serialized. The immutable templates are
    // identical across regions and are never tied to a window or a device.
    static const NativeVegetationPages pages{
        vegetationGrid(0),vegetationGrid(1),vegetationGrid(2),
        vegetationGrid(3),vegetationCanopyGrid(-1.f),vegetationCanopyGrid(-2.f),vegetationGrid(4)};
    return pages;
}
std::shared_ptr<const NativeTexturePage> nativeTurfTexture() {
    static const auto page=turfMicrostructure();
    return page;
}
}
