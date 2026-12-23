#include "NativeSolidCompiler.h"
#include "NativeSolidContinuity.h"
#include <vsgraysim/earth/EmissionPack.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>
#include <unordered_map>

namespace vsgraysim::earth::detail {
using namespace render;
namespace {



uint32_t packedBytes(uint32_t x,uint32_t y,uint32_t z,uint32_t w) {
    return x|(y<<8u)|(z<<16u)|(w<<24u);
}

std::array<uint32_t,4> solidTexel(const SolidPageSource& source,const std::vector<uint8_t>& texture,
                                  const glm::dvec2& uv,const std::array<uint32_t,4>& fallback) {
    const auto w=source.imagery_width,h=source.imagery_height;
    if(!w||!h||texture.size()!=size_t(w)*h*4)return fallback;
    const auto x=std::min(w-1,uint32_t(std::clamp(uv.x,0.,1.)*w));
    const auto y=std::min(h-1,uint32_t(std::clamp(uv.y,0.,1.)*h));
    const auto* pixel=texture.data()+4*(size_t(y)*w+x);
    return {pixel[0],pixel[1],pixel[2],pixel[3]};
}

double solidDecode(uint32_t srgb) {
    static const auto table=[] {
        std::array<double,256> result{};
        for(size_t i=0;i<result.size();++i) {
            const double s=double(i)/255.;
            result[i]=s<=.04045 ? s/12.92 : std::pow((s+.055)/1.055,2.4);
        }
        return result;
    }();
    return table[srgb];
}

void forSolidTexels(const SolidPageSource& source,const std::vector<uint8_t>& texture,
                    const glm::dvec2& uv,const auto& add) {
    const auto w=source.imagery_width,h=source.imagery_height;
    const double x=std::clamp(uv.x*w-.5,0.,double(w-1)),y=std::clamp(uv.y*h-.5,0.,double(h-1));
    const auto ix=uint32_t(x),iy=uint32_t(y);
    const double fx=x-ix,fy=y-iy;
    const auto point=[&](uint32_t px,uint32_t py){return texture.data()+4*(size_t(py)*w+px);};
    const auto nx=std::min(ix+1u,w-1),ny=std::min(iy+1u,h-1);
    add(point(ix,iy),(1.-fx)*(1.-fy));add(point(nx,iy),fx*(1.-fy));
    add(point(ix,ny),(1.-fx)*fy);add(point(nx,ny),fx*fy);
}

struct SolidAppearanceSample {
    std::array<double,4> color{};
    std::array<double,3> orm{};
    glm::dvec3 emission{};
    double specularStrength=255.;
};

SolidAppearanceSample sampleSolidAppearance(const SolidPageSource& source,
        const std::array<glm::dvec2,3>& uv,const std::array<uint32_t,4>& rgba,
        const std::array<uint32_t,4>& orm,bool filter) {
    SolidAppearanceSample result;
    const uint64_t bytes=uint64_t(source.imagery_width)*source.imagery_height*4;
    const bool color=filter&&bytes&&source.imagery_rgba.size()==bytes;
    const bool finish=filter&&bytes&&source.mr_rgba.size()==bytes;
    const bool emission=bytes&&source.emissive_rgba.size()==bytes;
    const bool specular=bytes&&source.normal_rgba.size()==bytes;
    if(!color)result.color={solidDecode(rgba[0]),solidDecode(rgba[1]),solidDecode(rgba[2]),double(rgba[3])};
    if(!finish)result.orm={double(orm[0]),double(orm[1]),double(orm[2])};
    if(!color&&!finish&&!emission&&!specular)return result;

    // Integrate the triangle footprint inside its own UV chart. Decode
    // base color before filtering. ORM tags and alpha modes are categorical.
    constexpr double share=1./3.;
    const auto centroid=(uv[0]+uv[1]+uv[2])*share;
    if(specular&&!filter)
        result.specularStrength=solidTexel(source,source.normal_rgba,centroid,{128,128,255,255})[3];
    if(specular&&filter)result.specularStrength=0.;
    for(const auto& vertex:uv) {
        const auto point=centroid+(vertex-centroid)*.5;
        if(color)forSolidTexels(source,source.imagery_rgba,point,[&](const uint8_t* pixel,double weight) {
            for(size_t c=0;c<3;++c)result.color[c]+=share*weight*solidDecode(pixel[c]);
            result.color[3]+=share*weight*pixel[3];
        });
        if(finish)forSolidTexels(source,source.mr_rgba,point,[&](const uint8_t* pixel,double weight) {
            for(size_t c=0;c<3;++c)result.orm[c]+=share*weight*pixel[c];
        });
        if(emission)forSolidTexels(source,source.emissive_rgba,point,[&](const uint8_t* pixel,double weight) {
            const auto rgb=readEmissionRgb(pixel,source.hdrEmission);
            result.emission+=glm::dvec3(rgb.r,rgb.g,rgb.b)*(share*weight);
        });
        if(specular&&filter)forSolidTexels(source,source.normal_rgba,point,[&](const uint8_t* pixel,double weight) {
            result.specularStrength+=share*weight*pixel[3];
        });
    }
    return result;
}

uint32_t solidEncode(double linear) {
    const double output=std::clamp(linear,0.,1.);
    const double value=output<=.0031308 ? 12.92*output : 1.055*std::pow(output,1./2.4)-.055;
    return uint32_t(std::lround(value*255.));
}

uint32_t solidAlbedo(std::array<uint32_t,4> rgba,const std::array<float,4>& tint) {
    return packedBytes(solidEncode(solidDecode(rgba[0])*tint[0]),solidEncode(solidDecode(rgba[1])*tint[1]),
        solidEncode(solidDecode(rgba[2])*tint[2]),
        uint32_t(std::lround(std::clamp(double(rgba[3])*tint[3],0.,255.))));
}

uint32_t solidNormal(const glm::dvec3& normal) {
    const auto byte=[](double v) {return uint32_t(int32_t(std::lround(std::clamp(v,-1.,1.)*127.)))&255u;};
    return packedBytes(byte(normal.x),byte(normal.y),byte(normal.z),0);
}

glm::dvec3 mappedSolidNormal(const SolidPageSource& source,const glm::dvec3& face,
    glm::dvec3 normal,const glm::dvec3& edgeU,const glm::dvec3& edgeV,
    const std::array<glm::dvec2,3>& uv,bool flipY,bool filter) {
    const auto magnitude=glm::length(normal);
    normal=magnitude>1.e-14?normal/magnitude:face;
    if(glm::dot(normal,face)<0.)normal=-normal;
    if(source.normal_rgba.empty())return normal;
    const auto du=uv[1]-uv[0],dv=uv[2]-uv[0];
    const double determinant=du.x*dv.y-du.y*dv.x;
    if(std::abs(determinant)<1.e-16)return normal;
    // Match the existing surface shader's derivative frame and atlas Y
    // convention. The reconstructed direction does not change the contour.
    auto tangent=(edgeU*dv.y-edgeV*du.y)/determinant;
    tangent-=normal*glm::dot(tangent,normal);
    if(glm::length(tangent)<1.e-12)return normal;
    tangent=glm::normalize(tangent);
    auto bitangent=glm::cross(normal,tangent);
    if(glm::dot(bitangent,(edgeV*du.x-edgeU*dv.x)/determinant)<0.)bitangent=-bitangent;
    const auto centroid=(uv[0]+uv[1]+uv[2])/3.;
    std::array<double,3> texel{};
    const uint64_t bytes=uint64_t(source.imagery_width)*source.imagery_height*4;
    if(filter&&bytes&&source.normal_rgba.size()==bytes) {
        forSolidTexels(source,source.normal_rgba,centroid,[&](const uint8_t* pixel,double weight) {
            for(size_t channel=0;channel<3;++channel)texel[channel]+=pixel[channel]*weight;
        });
    } else {
        const auto sampled=solidTexel(source,source.normal_rgba,centroid,{128,128,255,255});
        for(size_t channel=0;channel<3;++channel)texel[channel]=sampled[channel];
    }
    // A material can have a dielectric specular channel with no normal map.
    if(std::abs(texel[0]-128.)<1.e-8&&std::abs(texel[1]-128.)<1.e-8&&texel[2]>255.-1.e-8)return normal;
    const auto component=[&](size_t channel){return double(texel[channel])/127.5-1.;};
    const auto mapped=tangent*component(0)+bitangent*(component(1)*(flipY?-1.:1.))+normal*component(2);
    const double length=glm::length(mapped);
    return length>1.e-10&&glm::dot(mapped,face)>.13*length?mapped/length:normal;
}

constexpr int surfaceTexelSide=4;
constexpr int fineSurfaceTexelSide=8;
constexpr size_t surfaceTexelsPerTile=NativeSolidInstance::texelsPerTile;
static_assert(surfaceTexelSide*surfaceTexelSide==surfaceTexelsPerTile);
constexpr uint32_t maximumFineSurfaceCharts=4096;
constexpr uint32_t maximumDetailCharts=16384;

struct SolidTexelFit {
    struct Sample {
        glm::vec2 uv{};
        float distanceSquared=std::numeric_limits<float>::infinity();
    };
    uint32_t axis=0;
    std::array<Sample,surfaceTexelsPerTile> samples;
    std::unique_ptr<std::array<Sample,fineSurfaceTexelSide*fineSurfaceTexelSide>> fine;
};

template<int Side>
void fitSurfaceTexels(std::array<SolidTexelFit::Sample,Side*Side>& samples,uint32_t axis,
                      const std::array<SolidSurfaceVertex,3>& vertices,
                      const glm::dvec3& origin,double cellSize) {
    const size_t u=(axis+1u)%3u,v=(axis+2u)%3u;
    std::array<glm::dvec2,3> projected;
    for(size_t i=0;i<projected.size();++i) {
        const auto p=(vertices[i].position-origin)/cellSize;
        projected[i]={p[u],p[v]};
    }
    const auto a=projected[1]-projected[0],b=projected[2]-projected[0];
    const double determinant=a.x*b.y-a.y*b.x;
    if(std::abs(determinant)<1.e-12)return;
    const std::array edges{a,projected[2]-projected[1],-b};
    std::array<double,3> inverseEdgeLength{};
    for(size_t edge=0;edge<edges.size();++edge)
        inverseEdgeLength[edge]=1./glm::dot(edges[edge],edges[edge]);

    for(int y=0;y<Side;++y)for(int x=0;x<Side;++x) {
        auto& sample=samples[y*Side+x];
        if(sample.distanceSquared==0.f)continue;
        const glm::dvec2 point{(x+.5)/Side,(y+.5)/Side};
        const auto delta=point-projected[0];
        const double beta=(delta.x*b.y-delta.y*b.x)/determinant;
        const double gamma=(a.x*delta.y-a.y*delta.x)/determinant;
        if(beta>=0.&&gamma>=0.&&beta+gamma<=1.) {
            sample.uv=glm::vec2(vertices[0].uv*(1.-beta-gamma)+vertices[1].uv*beta+vertices[2].uv*gamma);
            sample.distanceSquared=0.f;
            continue;
        }
        for(size_t edge=0;edge<edges.size();++edge) {
            const auto fromStart=point-projected[edge];
            const double along=std::clamp(glm::dot(fromStart,edges[edge])*inverseEdgeLength[edge],0.,1.);
            const auto separation=fromStart-edges[edge]*along;
            const float squared=float(glm::dot(separation,separation));
            if(squared>=sample.distanceSquared)continue;
            sample.uv=glm::vec2(vertices[edge].uv*(1.-along)+vertices[(edge+1)%3].uv*along);
            sample.distanceSquared=squared;
        }
    }
}

template<size_t Count>
std::optional<std::array<uint32_t,Count>> sampleSurfaceTexels(
        const std::array<SolidTexelFit::Sample,Count>& samples,const SolidPageSource& source,
        const std::array<float,4>& tint) {
    std::array<uint32_t,Count> tile;
    for(size_t i=0;i<tile.size();++i) {
        if(!std::isfinite(samples[i].distanceSquared))return {};
        std::array<double,3> linear{};
        forSolidTexels(source,source.imagery_rgba,glm::dvec2(samples[i].uv),
            [&](const uint8_t* pixel,double weight) {
                for(size_t channel=0;channel<linear.size();++channel)
                    linear[channel]+=weight*solidDecode(pixel[channel]);
            });
        tile[i]=packedBytes(solidEncode(linear[0]*tint[0]),solidEncode(linear[1]*tint[1]),
            solidEncode(linear[2]*tint[2]),255u);
    }
    return tile;
}

struct SolidColorChart {uint32_t first=0;bool fine=false;};

SolidColorChart appendSurfaceTexels(const SolidTexelFit& fit,const SolidPageSource& source,
                                    const std::array<float,4>& tint,std::vector<uint32_t>& atlas) {
    auto count=atlas.size()/surfaceTexelsPerTile;
    const auto aligned=(count+3u)&~size_t{3};
    if(fit.fine&&aligned+4u<=NativeSolidInstance::maximumSurfaceTiles) {
        if(const auto fine=sampleSurfaceTexels(*fit.fine,source,tint)) {
            // Reserve four subtiles only when the photo provides contrast at
            // this scale. The atlas places the four subtiles in one 8x8 square.
            const auto luminance=[](uint32_t color) {
                return (color&255u)+2u*((color>>8u)&255u)+((color>>16u)&255u);
            };
            const auto [low,high]=std::minmax_element(fine->begin(),fine->end(),[&](auto a,auto b) {
                return luminance(a)<luminance(b);
            });
            if(luminance(*high)-luminance(*low)>=4u*18u) {
                atlas.resize(aligned*surfaceTexelsPerTile,0);
                for(size_t block=0;block<4;++block)for(size_t y=0;y<4;++y) {
                    const auto row=fine->begin()+(y+(block/2)*4)*fineSurfaceTexelSide+(block%2)*4;
                    atlas.insert(atlas.end(),row,row+4);
                }
                return {uint32_t(aligned)+1u,true};
            }
        }
    }
    if(count>=NativeSolidInstance::maximumSurfaceTiles)return {};
    const auto tile=sampleSurfaceTexels(fit.samples,source,tint);
    // The constant-color path needs no separate atlas allocation.
    if(!tile||std::all_of(tile->begin()+1,tile->end(),[&](uint32_t value){return value==tile->front();}))return {};
    atlas.insert(atlas.end(),tile->begin(),tile->end());
    return {uint32_t(count)+1u,false};
}

struct SolidFit {
    glm::dvec3 point{},face{},normal{},emission{};
    std::array<double,4> color{};
    std::array<double,3> orm{};
    double area=0.,projectedArea=0.,specularStrength=0.,transmission=0.;
    glm::dvec3 minimum{1.,1.,1.},maximum{};
    std::array<uint64_t,3> coverage{};
    std::unique_ptr<SolidTexelFit> texels;
    bool cap=false,glass=false,emitter=false,authoredTransmission=false;
};

// Project the clipped triangles conservatively into the three possible charts.
// The dominant axis is selected later from the accumulated plane, so adjacent
// fragments can contribute before the final normal is known.
void coverSolidFit(SolidFit& fit,const std::array<glm::dvec3,3>& vertices,
                   const glm::dvec3& origin,double cellSize) {
    constexpr int resolution=8;
    // Allow for the stored plane normal's SNORM8 and independent fitted offset.
    constexpr double padding=.012;
    std::array<glm::dvec3,3> points;
    for(size_t i=0;i<points.size();++i) {
        points[i]=(vertices[i]-origin)/cellSize;
        for(size_t axis=0;axis<3;++axis) {
            points[i][axis]=std::clamp(points[i][axis],0.,1.);
            fit.minimum[axis]=std::min(fit.minimum[axis],points[i][axis]);
            fit.maximum[axis]=std::max(fit.maximum[axis],points[i][axis]);
        }
    }
    for(uint32_t axis=0;axis<3;++axis) {
        auto& mask=fit.coverage[axis];
        if(mask==UINT64_MAX)continue;
        const size_t u=axis==0?1:0,v=axis==2?1:2;
        std::array<glm::dvec2,3> projected;
        for(size_t i=0;i<projected.size();++i)
            projected[i]={points[i][u],points[i][v]};
        const auto a=projected[1]-projected[0],b=projected[2]-projected[0];
        const double winding=a.x*b.y-a.y*b.x;
        if(std::abs(winding)<1.e-12)continue;
        const auto tile=[](double coordinate) {
            return std::clamp(int(std::floor(coordinate*resolution)),0,resolution-1);
        };
        const int left=tile(std::min({projected[0].x,projected[1].x,projected[2].x})-padding);
        const int right=tile(std::max({projected[0].x,projected[1].x,projected[2].x})+padding);
        const int bottom=tile(std::min({projected[0].y,projected[1].y,projected[2].y})-padding);
        const int top=tile(std::max({projected[0].y,projected[1].y,projected[2].y})+padding);
        std::array<glm::dvec2,3> insideNormals;
        std::array<double,3> support;
        for(size_t i=0;i<projected.size();++i) {
            const auto edge=projected[(i+1)%projected.size()]-projected[i];
            auto& n=insideNormals[i];
            const double sign=winding>0.?1.:-1.;
            n={-sign*edge.y,sign*edge.x};
            support[i]=(std::abs(n.x)+std::abs(n.y))*(.5/resolution+padding);
        }
        for(int y=bottom;y<=top;++y)for(int x=left;x<=right;++x) {
            const uint64_t bit=uint64_t(1)<<(y*resolution+x);
            if(mask&bit)continue;
            const glm::dvec2 centre{(x+.5)/resolution,(y+.5)/resolution};
            bool intersects=true;
            for(size_t i=0;i<projected.size();++i) {
                const auto delta=centre-projected[i];
                const auto n=insideNormals[i];
                if(n.x*delta.x+n.y*delta.y<-support[i]) {intersects=false;break;}
            }
            if(intersects)mask|=bit;
        }
    }
}

NativeSolidDisplayPatch solidDisplayPatch(const SolidFit& fit) {
    NativeSolidDisplayPatch patch;
    for(size_t axis=1;axis<3;++axis)
        if(std::abs(fit.face[axis])>std::abs(fit.face[patch.projectionAxis()]))patch.projectionAndCount=uint32_t(axis);
    const auto mask=fit.coverage[patch.projectionAxis()];
    patch.mask={uint32_t(mask),uint32_t(mask>>32u)};
    const size_t u=patch.projectionAxis()==0?1:0,v=patch.projectionAxis()==2?1:2;
    const auto coordinate=[](double normalized,bool high) {
        const double expanded=std::clamp(normalized+(high?.014:-.014),0.,1.)*255.;
        return uint32_t(high?std::ceil(expanded):std::floor(expanded));
    };
    patch.bounds=packedBytes(coordinate(fit.minimum[u],false),coordinate(fit.minimum[v],false),
        coordinate(fit.maximum[u],true),coordinate(fit.maximum[v],true));
    return patch;
}

struct SolidFitGroup {
    std::array<SolidFit,4> layers;
    size_t count=0;

    SolidFit* select(const glm::dvec3& point,const glm::dvec3& normal,double area,double cellSize,
                     bool glass,bool emitter,bool authoredTransmission,
                     const SolidAppearanceSample& sample,bool refined) {
        auto last=layers.begin()+count;
        const auto matching=std::find_if(layers.begin(),last,[&](const auto& fit) {
            if(glass!=fit.glass||emitter!=fit.emitter||authoredTransmission!=fit.authoredTransmission||
               glm::dot(normal,fit.face)<.82*fit.area)return false;
            const auto separation=std::abs(glm::dot(normal,point-fit.point/fit.area))/cellSize;
            if(separation>.12)return false;
            // Retain a second close skin for inlaid trim over upholstery or
            // sheet metal. Coplanar fragments stay in a single UV chart.
            if(refined&&separation>.025&&
               (std::abs(sample.orm[2]-fit.orm[2]/fit.area)>128.||
                std::abs(sample.orm[1]-fit.orm[1]/fit.area)>96.))return false;
            return true;
        });
        if(matching!=last)return &*matching;
        if(count<layers.size())return &layers[count++];
        auto least=std::min_element(layers.begin(),last,[](const auto& a,const auto& b){return a.area<b.area;});
        if(least->area>=area)return nullptr;
        *least={};
        return &*least;
    }
};


} // namespace

SolidPageStats compileSolidPages(const SolidPageSource& surface,const SolidGrid& physicalGrid,
    const std::vector<bool>& dirty,const NativeSolidInstance* previous,NativeSolidInstance& result) {
    const auto& occupancy=surface.occupancy;
    const auto& owner=surface.owner;
    const auto& paint=surface.paint;
    const auto& tint=surface.tint;
    const auto origin=surface.origin;
    const auto subdivision=surface.subdivision;
    const auto cellSize=surface.physicalCellSize/double(subdivision);
    const auto& dimensions=result.dimensions;
    const bool thin=surface.thin,terrain=result.terrain,refined=subdivision>1;
    const bool bakeTexels=surface.bakeTexels,requestedFineTexels=surface.requestedFineTexels;
    const bool hasNormals=surface.hasNormals,blended=surface.hasMaterialBlend;
    const SolidGrid grid({int(dimensions[0]),int(dimensions[1]),int(dimensions[2])});
    for(int axis=0;axis<3;++axis)
        if(!subdivision||dimensions[axis]%subdivision||surface.parentOffset[axis]<0||
           dimensions[axis]/subdivision+uint64_t(surface.parentOffset[axis])>uint64_t(physicalGrid.dimensions[axis])||
           (!refined&&grid.dimensions[axis]!=physicalGrid.dimensions[axis]))
            throw std::invalid_argument("solid display grid outside physical bounds");
    if(dirty.size()!=grid.pages()||result.pages.size()!=grid.pages()||
       (previous&&previous->pages.size()!=grid.pages())||
       occupancy.size()!=size_t(physicalGrid.dimensions[0])*physicalGrid.dimensions[1]*physicalGrid.dimensions[2])
        throw std::invalid_argument("solid publication grid mismatch");
    SolidPageStats stats;
    std::vector<std::shared_ptr<NativeSolidPage>> rebuilt(grid.pages());
    const uint32_t plain=solidAlbedo(terrain?std::array<uint32_t,4>{106,100,88,255}:
                                    std::array<uint32_t,4>{255,255,255,255},tint);
    const auto plainSurface=packedBytes(terrain?214u:140u,0,255,
        NativeSolidCell::Occupied|(thin?uint32_t(NativeSolidCell::Thin):0u));
    for(uint32_t z=0;z<grid.bricks[2];++z)for(uint32_t y=0;y<grid.bricks[1];++y)for(uint32_t x=0;x<grid.bricks[0];++x) {
        const auto page=grid.brick(x,y,z);
        if(!dirty[page])continue;
        result.pages[page].reset();
        // Refined pages contain only display surfaces. Interior and structural
        // occupancy stays in the physical volume used for section views.
        if(refined)continue;
        for(uint32_t vz=z*solidEdge;vz<std::min((z+1)*solidEdge,result.dimensions[2]);++vz)
            for(uint32_t vy=y*solidEdge;vy<std::min((y+1)*solidEdge,result.dimensions[1]);++vy)
                for(uint32_t vx=x*solidEdge;vx<std::min((x+1)*solidEdge,result.dimensions[0]);++vx) {
                    if(!occupancy[grid.index(vx,vy,vz)])continue;
                    auto& target=rebuilt[page];
                    if(!target)target=std::make_shared<NativeSolidPage>();
                    auto& cell=target->cells[SolidGrid::cell({vx,vy,vz})];
                    cell.rgba=plain;cell.surface=plainSurface;
                }
    }

    // Fit a bounded implicit plane within each owning cell. Source vertices
    // are used for attribute baking only, and never transferred for tracing.
    std::unordered_map<uint32_t,SolidFit> fits;
    std::unordered_map<uint32_t,SolidFitGroup> detailFits;
    uint32_t fineSurfaceCharts=0,detailCharts=0;
    const auto bakeTriangle=[&](uint32_t index,const std::array<SolidSurfaceVertex,3>& triangle) {
        const auto at=grid.xyz(index);
        const auto page=grid.page(at);
        if(!dirty[page]||(!refined&&!rebuilt[page]))return;
        const auto a=triangle[0].position,b=triangle[1].position,c=triangle[2].position;
        const auto n=glm::cross(b-a,c-a);
        const double area=glm::length(n);
        if(!std::isfinite(area)||area<=1.e-15)return;
        const auto face=n/area;
        const auto point=(a+b+c)/3.;
        const std::array verticesUv{triangle[0].uv,triangle[1].uv,triangle[2].uv};
        const auto uv=(verticesUv[0]+verticesUv[1]+verticesUv[2])/3.;
        if(!std::isfinite(uv.x)||!std::isfinite(uv.y))return;
        const auto normal=hasNormals?(triangle[0].normal+triangle[1].normal+triangle[2].normal)/3.:face;
        const bool cap=terrain&&face.y>.15;
        const auto rgba=solidTexel(surface,surface.imagery_rgba,uv,{255,255,255,255});
        const auto orm=solidTexel(surface,surface.mr_rgba,uv,{255,terrain?214u:140u,0,255});
        const bool glass=blended&&orm[3]<255;
        const bool authoredTransmission=glass&&orm[3]>0;
        if(rgba[3]<13&&!glass)return;
        const auto appearanceSample=sampleSolidAppearance(surface,verticesUv,rgba,orm,thin&&!terrain);
        const bool emitter=glm::length(appearanceSample.emission)>.002;
        SolidFit* selected=nullptr;
        if(thin&&!terrain) {
            selected=detailFits[index].select(point,face,area,cellSize,glass,emitter,authoredTransmission,appearanceSample,refined);
            if(!selected)return;
        } else {
            auto& fit=fits[index];
            if(fit.area>0.) {
                if(fit.cap&&!cap)return;
                if(fit.cap!=cap||fit.glass!=glass||fit.authoredTransmission!=authoredTransmission||
                   glm::dot(face,fit.face)<.75*fit.area) {
                    if(fit.cap==cap&&area<=fit.area)return;
                    fit={};
                }
            }
            selected=&fit;
        }
        if(refined&&!rebuilt[page])rebuilt[page]=std::make_shared<NativeSolidPage>();
        auto& fit=*selected;
        const auto mapped=mappedSolidNormal(surface,face,normal,b-a,c-a,verticesUv,!thin,thin&&!terrain);
        fit.point+=point*area;fit.face+=face*area;fit.normal+=mapped*area;
        for(size_t channel=0;channel<3;++channel) {
            fit.color[channel]+=appearanceSample.color[channel]*area;
            fit.orm[channel]+=appearanceSample.orm[channel]*area;
        }
        fit.color[3]+=appearanceSample.color[3]*area;
        fit.emission+=appearanceSample.emission*area;
        fit.specularStrength+=appearanceSample.specularStrength*area;
        if(authoredTransmission)fit.transmission+=double(orm[3]-1)/253.*area;
        fit.projectedArea+=.5*std::max({std::abs(n.x),std::abs(n.y),std::abs(n.z)});
        fit.area+=area;fit.cap=cap;fit.glass=glass;fit.emitter=emitter;
        fit.authoredTransmission=authoredTransmission;
        if(thin&&!terrain) {
            const auto cellOrigin=origin+cellSize*glm::dvec3(at[0],at[1],at[2]);
            coverSolidFit(fit,{a,b,c},cellOrigin,cellSize);
            const bool detail=requestedFineTexels&&refined;
            if(bakeTexels&&!glass&&!emitter&&rgba[3]>=250u&&(orm[2]==0u||detail)) {
                if(!fit.texels) {
                    fit.texels=std::make_unique<SolidTexelFit>();
                    for(uint32_t axis=1;axis<3;++axis)
                        if(std::abs(face[axis])>std::abs(face[fit.texels->axis]))fit.texels->axis=axis;
                    const auto& color=appearanceSample.color;
                    const bool foliageColor=color[1]>color[0]*1.05+.002&&color[1]>color[2]*1.12+.003;
                    // Preserve the existing leaf allocation. Also promote real
                    // high-frequency charts (instruments, trim, markings)
                    // according to source texel density, independent of colour.
                    const bool leaf=foliageColor&&std::abs(face.y)<.93;
                    const glm::dvec2 scale(surface.imagery_width,surface.imagery_height);
                    const auto du=(verticesUv[1]-verticesUv[0])*scale;
                    const auto dv=(verticesUv[2]-verticesUv[0])*scale;
                    const auto sourceArea=std::abs(du.x*dv.y-du.y*dv.x);
                    const auto denseEdge=[&](glm::dvec2 tex,glm::dvec3 edge) {
                        return glm::dot(tex,tex)*cellSize*cellSize>=4.*glm::dot(edge,edge);
                    };
                    const bool detailed=sourceArea*cellSize*cellSize>=4.*area||
                        denseEdge(du,b-a)||denseEdge(dv,c-a)||denseEdge(dv-du,c-b);
                    if(detail&&((leaf&&fineSurfaceCharts<maximumFineSurfaceCharts)||
                              (!leaf&&detailed&&detailCharts<maximumDetailCharts))) {
                        fit.texels->fine=std::make_unique<std::array<SolidTexelFit::Sample,
                            fineSurfaceTexelSide*fineSurfaceTexelSide>>();
                        if(leaf)++fineSurfaceCharts;else ++detailCharts;
                    }
                }
                fitSurfaceTexels<surfaceTexelSide>(fit.texels->samples,fit.texels->axis,triangle,cellOrigin,cellSize);
                if(fit.texels->fine)
                    fitSurfaceTexels<fineSurfaceTexelSide>(*fit.texels->fine,fit.texels->axis,triangle,cellOrigin,cellSize);
            }
        }
    };
    for(size_t i=0;i<owner.size();++i) {
        const auto index=owner[i];
        if(index>=occupancy.size()||!occupancy[index])continue;
        if(!refined&&previous&&!dirty[grid.page(grid.xyz(index))])continue;
        std::array<SolidSurfaceVertex,3> triangle;
        if(!surface.triangle(i,triangle))continue;
        if(!refined) {
            bakeTriangle(index,triangle);
            continue;
        }
        auto at=physicalGrid.xyz(index);
        for(int axis=0;axis<3;++axis)at[axis]-=uint32_t(surface.parentOffset[axis]);
        if(at[0]>=dimensions[0]/subdivision||at[1]>=dimensions[1]/subdivision||at[2]>=dimensions[2]/subdivision)
            continue;
        const auto minimum=origin+surface.physicalCellSize*glm::dvec3(at[0],at[1],at[2]);
        subdivideSolidTriangle(triangle,minimum,surface.physicalCellSize,subdivision,[&](const auto& child,const auto& part) {
            const auto childIndex=grid.index(at[0]*subdivision+child[0],at[1]*subdivision+child[1],
                at[2]*subdivision+child[2]);
            bakeTriangle(uint32_t(childIndex),part);
        });
    }
    std::vector<uint32_t> surfaceTexels;
    const auto fitCell=[&](uint32_t index,const SolidFit& fit,const glm::dvec3& emission,bool extraLayer=false) {
        const auto at=grid.xyz(index);
        NativeSolidCell cell;
        const auto blend=[&](size_t channel){return solidEncode(fit.color[channel]*tint[channel]/fit.area);};
        const auto material=[&](size_t channel){return uint32_t(std::lround(fit.orm[channel]/fit.area));};
        const auto alpha=uint32_t(std::lround(std::clamp(fit.color[3]*tint[3]/fit.area,0.,255.)));
        cell.rgba=packedBytes(blend(0),blend(1),blend(2),alpha);
        cell.emission=packEmissionRgb({float(emission.x),float(emission.y),float(emission.z)});
        const auto face=glm::normalize(fit.face);
        const double smoothLength=glm::length(fit.normal);
        cell.normal=solidNormal(face);
        const auto specularByte=uint32_t(std::lround(std::clamp(fit.specularStrength/fit.area,0.,255.)));
        cell.shadingNormal=solidNormal(smoothLength>1.e-14?fit.normal/smoothLength:face)|((255u-specularByte)<<24u);
        uint32_t flags=NativeSolidCell::Occupied;
        if(fit.cap||!terrain) {
            const auto centre=origin+glm::dvec3(at[0]+.5,at[1]+.5,at[2]+.5)*cellSize;
            cell.plane=float(glm::dot(face,fit.point/fit.area-centre));
            flags|=NativeSolidCell::Contour;
        }
        // Broad, opaque sheets can bound a solid half-cell and conservatively
        // cover numerical gaps at adjacent contours. Glass and narrow
        // overhangs still require their actual analytical interface.
        const bool opaqueCoverage=alpha>=250&&fit.projectedArea>=.70*cellSize*cellSize;
        if(refined||(thin&&!opaqueCoverage)||fit.glass||extraLayer)flags|=NativeSolidCell::Thin;
        if(fit.glass)flags|=NativeSolidCell::Glass;
        if(fit.authoredTransmission) {
            flags|=NativeSolidCell::AuthoredTransmission;
            cell.normal|=uint32_t(std::lround(std::clamp(fit.transmission/fit.area,0.,1.)*255.))<<24u;
        }
        const auto metalness=material(2);
        if(fit.texels&&alpha>=250u&&!fit.glass&&cell.emission==0u&&(metalness==0u||(refined&&requestedFineTexels))) {
            const auto chart=appendSurfaceTexels(*fit.texels,surface,tint,surfaceTexels);
            if(chart.first) {
                flags|=NativeSolidCell::ColorPatch;
                const auto format=chart.fine?NativeSolidCell::colorPatchFine:0u;
                cell.normal|=(fit.texels->axis|format)<<24u;
                cell.emission=chart.first;
            }
        }
        const auto roughness=double(material(1))/255.;
        const auto variance=std::max(0.,1.-smoothLength/fit.area);
        const auto filtered=std::sqrt(std::sqrt(std::min(1.,std::pow(roughness,4.)+.5*variance)));
        cell.surface=packedBytes(uint32_t(std::lround(filtered*255.)),metalness,material(0),flags);
        return cell;
    };
    for(const auto& [index,fit]:fits) {
        const auto at=grid.xyz(index);
        rebuilt[grid.page(at)]->cells[SolidGrid::cell(at)]=fitCell(index,fit,fit.emission/fit.area);
    }
    std::vector<uint32_t> orderedFits;
    orderedFits.reserve(detailFits.size());
    for(const auto& fit:detailFits)orderedFits.push_back(fit.first);
    std::sort(orderedFits.begin(),orderedFits.end());
    for(uint32_t index:orderedFits) {
        const auto& group=detailFits.at(index);
        const auto end=group.layers.begin()+group.count;
        const auto main=std::max_element(group.layers.begin(),end,[](const auto& a,const auto& b){return a.area<b.area;});
        auto emission=main->emission/main->area;
        if(!main->glass&&!main->emitter) {
            // A thin luminous trim can cover part of the same projected cell
            // as its opaque backing. Preserve that measured coverage without
            // dragging its normal, paint or opacity onto the painted surface.
            const auto normal=glm::normalize(main->face);
            const auto point=main->point/main->area;
            double area=main->area;
            glm::dvec3 radiance=main->emission;
            for(auto layer=group.layers.begin();layer!=end;++layer) {
                if(!layer->emitter||layer->glass||glm::dot(normal,layer->face)<.82*layer->area||
                   std::abs(glm::dot(normal,layer->point/layer->area-point))>.35*cellSize)continue;
                area+=layer->area;
                radiance+=layer->emission;
            }
            emission=radiance/area;
        }
        const auto at=grid.xyz(index);
        auto& page=*rebuilt[grid.page(at)];
        const auto cell=SolidGrid::cell(at);
        page.cells[cell]=fitCell(index,*main,emission);
        auto patch=solidDisplayPatch(*main);
        if(group.count>1) {
            if(page.displayCells.empty())page.displayCells.resize(NativeSolidPage::cellCount);
            patch.firstLayer=uint32_t(page.displayCells.size());
            for(auto layer=group.layers.begin();layer!=end;++layer) {
                if(layer==main)continue;
                const auto coverage=solidDisplayPatch(*layer);
                if((coverage.mask[0]|coverage.mask[1])==0)continue;
                page.displayCells.push_back(fitCell(index,*layer,layer->emission/layer->area,true));
                page.displayCells.push_back(std::bit_cast<NativeSolidCell>(coverage));
                patch.projectionAndCount+=4;
            }
            if(!patch.layerCount())patch.firstLayer=0;
        }
        const bool full=patch.bounds==0xffff0000u&&patch.mask==std::array<uint32_t,2>{UINT32_MAX,UINT32_MAX};
        if(patch.layerCount()||(!full&&(patch.mask[0]|patch.mask[1])!=0)) {
            if(page.displayCells.empty())page.displayCells.resize(NativeSolidPage::cellCount);
            page.displayCells[cell]=std::bit_cast<NativeSolidCell>(patch);
        }
    }
    if(refined&&bakeTexels)publishSolidContinuity(rebuilt,dimensions,cellSize);
    for(const auto& entry:paint) {
        const auto& low=entry.low;
        const auto& high=entry.high;
        const auto& color=entry.color;
        const auto byte=[](double n){return uint32_t(std::lround(n*255.));};
        const auto rgba=packedBytes(byte(color[0]),byte(color[1]),byte(color[2]),0);
        const auto orm=packedBytes(byte(entry.roughness),byte(entry.metalness),0,0);
        const auto applyPaint=[&](NativeSolidCell& cell) {
            cell.rgba=(cell.rgba&0xff000000u)|rgba;
            cell.surface=(cell.surface&0xffff0000u)|orm;
            constexpr uint32_t colorPatchFlag=NativeSolidCell::ColorPatch<<24u;
            if(cell.surface&colorPatchFlag) {
                cell.surface&=~colorPatchFlag;
                cell.normal&=0x00ffffffu;
                cell.emission=0u;
            }
        };
        std::array<uint32_t,3> begin{},end{};
        for(size_t axis=0;axis<3;++axis) {
            const auto coordinate=[&](double coordinateM) {
                return uint32_t(std::clamp(std::ceil((coordinateM-origin[axis])/cellSize-.5),0.,
                    double(result.dimensions[axis])));
            };
            begin[axis]=coordinate(low[axis]);
            end[axis]=coordinate(high[axis]);
        }
        for(uint32_t z=begin[2];z<end[2];++z)for(uint32_t y=begin[1];y<end[1];++y)for(uint32_t x=begin[0];x<end[0];++x) {
            const std::array coordinate{x,y,z};
            if(auto& page=rebuilt[grid.page(coordinate)]) {
                const auto index=SolidGrid::cell(coordinate);
                auto& cell=page->cells[index];
                if((cell.surface>>24u)&NativeSolidCell::Occupied)applyPaint(cell);
                if(!page->displayCells.empty()) {
                    const auto patch=std::bit_cast<NativeSolidDisplayPatch>(page->displayCells[index]);
                    for(uint32_t layer=0;layer<patch.layerCount();++layer) {
                        auto& extra=page->displayCells[patch.firstLayer+2*layer];
                        applyPaint(extra);
                    }
                }
            }
        }
    }
    for(size_t i=0;i<rebuilt.size();++i)if(auto& page=rebuilt[i]) {
        if(previous&&previous->pages[i]&&page->cells==previous->pages[i]->cells&&
           page->displayCells==previous->pages[i]->displayCells)result.pages[i]=previous->pages[i];
        else {result.pages[i]=std::move(page);++stats.built;}
    }
    for(size_t i=0;i<result.pages.size();++i)if(const auto& page=result.pages[i]) {
        if(previous&&page==previous->pages[i])++stats.reused;
        if(blended&&!result.glass) {
            const auto glass=[](const auto& cell){return ((cell.surface>>24u)&NativeSolidCell::Glass)!=0;};
            result.glass=std::any_of(page->cells.begin(),page->cells.end(),glass);
            for(size_t layer=NativeSolidPage::cellCount;!result.glass&&layer<page->displayCells.size();layer+=2)
                result.glass=glass(page->displayCells[layer]);
        }
    }
    if(!surfaceTexels.empty())
        result.surfaceTexels=std::make_shared<const std::vector<uint32_t>>(std::move(surfaceTexels));
    return stats;
}

}
