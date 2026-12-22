#include "vsgraysim/render/NativeVoxelQuery.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace vsgraysim::render {
namespace {

using DVec=std::array<double,3>;
using IVec=std::array<int64_t,3>;
constexpr int64_t edge=NativeSolidPage::edge;
constexpr double parallelTolerance=1.e-10;
constexpr double infinity=std::numeric_limits<double>::infinity();

struct Ray {
    DVec origin,direction;
};

struct Walk {
    IVec cell{},step{};
    DVec next{infinity,infinity,infinity},delta{};
    double distance=0;
};

double dot(DVec a,DVec b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}

DVec cross(DVec a,DVec b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}

DVec pointAt(const Ray& ray,double distance) {
    return {std::fma(ray.direction[0],distance,ray.origin[0]),
            std::fma(ray.direction[1],distance,ray.origin[1]),
            std::fma(ray.direction[2],distance,ray.origin[2])};
}

DVec cellNormal(const NativeSolidCell& cell) {
    DVec normal{};
    for (size_t axis=0;axis<3;++axis) {
        const int bits=int((cell.normal>>(8*axis))&255u);
        normal[axis]=std::max(-1.,double(bits<128?bits:bits-256)/127.);
    }
    const double length=std::sqrt(dot(normal,normal));
    if (length>1.e-10) for (double& component:normal) component/=length;
    return normal;
}

std::optional<Ray> localRay(const NativeMatrix& m,NativeVec3 gridOrigin,const NativeVoxelQueryRay& world) {
    const DVec x{m[0],m[1],m[2]},y{m[4],m[5],m[6]},z{m[8],m[9],m[10]};
    const std::array rows{cross(y,z),cross(z,x),cross(x,y)};
    const double determinant=dot(x,rows[0]);
    if (determinant==0 || !std::isfinite(determinant)) return std::nullopt;
    const DVec origin{double(world.origin[0])-m[12],double(world.origin[1])-m[13],double(world.origin[2])-m[14]};
    const DVec direction{world.direction[0],world.direction[1],world.direction[2]};
    Ray local{};
    for (size_t axis=0;axis<3;++axis) {
        local.origin[axis]=dot(rows[axis],origin)/determinant-gridOrigin[axis];
        local.direction[axis]=dot(rows[axis],direction)/determinant;
        if (!std::isfinite(local.origin[axis]) || !std::isfinite(local.direction[axis])) return std::nullopt;
    }
    return local;
}

bool surfaceMayHideHit(const NativeVoxelScene& scene,const NativeSurfaceDraw& draw,
                       const NativeVoxelQueryRay& ray,float maxDistance) {
    const auto local=localRay(draw.pose,{},ray);
    if(!local)return true;
    const auto directionSquared=dot(local->direction,local->direction);
    if(directionSquared<=0)return true;
    const auto intersects=[&](uint32_t index) {
        const auto& sphere=scene.geometry[index]->sphere;
        if(sphere[3]<0)return true;
        const DVec offset{local->origin[0]-sphere[0],local->origin[1]-sphere[1],local->origin[2]-sphere[2]};
        const double distance=std::clamp(-dot(offset,local->direction)/directionSquared,
            double(ray.nearDistance),double(maxDistance));
        const auto nearest=pointAt(Ray{offset,local->direction},distance);
        return dot(nearest,nearest)<=double(sphere[3])*sphere[3];
    };
    if(intersects(draw.geometry))return true;
    return std::any_of(draw.lod.begin(),draw.lod.end(),[&](const auto& lod) {
        return lod.geometry!=UINT32_MAX&&intersects(lod.geometry);
    });
}

bool intersectGrid(const Ray& ray,IVec dimensions,double size,double& begin,double& end) {
    for (size_t axis=0;axis<3;++axis) {
        const double extent=dimensions[axis]*size;
        const double speed=ray.direction[axis];
        if (std::abs(speed)<parallelTolerance) {
            if (ray.origin[axis]<0 || ray.origin[axis]>=extent) return false;
            continue;
        }
        const double a=-ray.origin[axis]/speed,b=(extent-ray.origin[axis])/speed;
        begin=std::max(begin,std::min(a,b));
        end=std::min(end,std::max(a,b));
        if (end<=begin) return false;
    }
    return end>begin;
}

bool inside(IVec coordinate,IVec dimensions) {
    for (size_t axis=0;axis<3;++axis)
        if (coordinate[axis]<0 || coordinate[axis]>=dimensions[axis]) return false;
    return true;
}

Walk startWalk(const Ray& ray,double size,IVec dimensions,double begin) {
    Walk walk;
    walk.distance=begin;
    const auto point=pointAt(ray,begin);
    for (size_t axis=0;axis<3;++axis) {
        const double speed=ray.direction[axis];
        const int64_t step=(speed>0)-(speed<0);
        walk.cell[axis]=std::clamp(int64_t(std::floor(point[axis]/size+step*1.e-5)),int64_t(0),dimensions[axis]-1);
        if (std::abs(speed)<parallelTolerance) continue;
        walk.step[axis]=step;
        const double boundary=(walk.cell[axis]+(step>0))*size;
        walk.next[axis]=std::max(begin,begin+(boundary-point[axis])/speed);
        walk.delta[axis]=size/std::abs(speed);
    }
    return walk;
}

double nextBoundary(const Walk& walk) {
    return *std::min_element(walk.next.begin(),walk.next.end());
}

void advance(Walk& walk,double boundary) {
    for (size_t axis=0;axis<3;++axis) {
        if (walk.next[axis]>boundary) continue;
        walk.cell[axis]+=walk.step[axis];
        walk.next[axis]+=walk.delta[axis];
    }
    walk.distance=boundary;
}

const NativeSolidPage* readBrick(const NativeSolidInstance& instance,IVec dimensions,IVec brick) {
    const auto index=(brick[2]*dimensions[1]+brick[1])*dimensions[0]+brick[0];
    return size_t(index)<instance.pages.size()?instance.pages[size_t(index)].get():nullptr;
}

size_t cellIndex(IVec cell) {
    return size_t((cell[2]*edge+cell[1])*edge+cell[0]);
}

std::array<uint32_t,3> unsignedCoordinates(IVec coordinate) {
    return {uint32_t(coordinate[0]),uint32_t(coordinate[1]),uint32_t(coordinate[2])};
}

// The column surface is h(x,z)=a+b*x+c*z+d*x*z in normalised cell
// coordinates. Restriction to a ray segment gives an exact quadratic.
std::array<double,4> heightCoefficients(const NativeSolidCell& cell) {
    const double a=cell.plane, b=(cell.normal&65535u)/65535., c=(cell.shadingNormal&65535u)/65535.;
    const double d=(((cell.normal>>16)&255u)|((cell.shadingNormal>>8)&65280u))/65535.;
    return {a,b-a,c-a,a-b-c+d};
}
double heightOffset(const std::array<double,4>& h,DVec p) {
    return p[1]-h[0]-h[1]*p[0]-h[2]*p[2]-h[3]*p[0]*p[2];
}
std::optional<double> intersectHeight(const NativeSolidCell& cell,DVec p,DVec step) {
    const auto h=heightCoefficients(cell);
    const double c=heightOffset(h,p);
    if(c<=0.)return 0.;
    const double b=step[1]-(h[1]+h[3]*p[2])*step[0]-(h[2]+h[3]*p[0])*step[2];
    const double a=-h[3]*step[0]*step[2];
    const double discriminant=b*b-4.*a*c;
    if(discriminant<0.)return {};
    // The first descending root is 2c/(-b+sqrt(D)), also valid for a=0.
    const double denominator=std::sqrt(discriminant)-b;
    if(denominator<=0.||2.*c>denominator*(1.+1.e-6))return {};
    return std::min(1.,2.*c/denominator);
}

std::optional<NativeVoxelQueryHit> sampleCap(
    const NativeSolidInstance& instance,size_t index,IVec dimensions,IVec brickDimensions,
    const Ray& ray,double cut,DVec normal,bool occupancy) {
    const double size=instance.cellSize;
    auto point=pointAt(ray,cut);
    IVec coordinate{},brick{},local{};
    for (size_t axis=0;axis<3;++axis) {
        point[axis]+=normal[axis]*(size*1.e-4);
        coordinate[axis]=int64_t(std::floor(point[axis]/size));
        brick[axis]=coordinate[axis]/edge;
        local[axis]=coordinate[axis]-brick[axis]*edge;
    }
    if (!inside(coordinate,dimensions)) return std::nullopt;
    const auto* page=readBrick(instance,brickDimensions,brick);
    if (!page) return std::nullopt;
    auto cell=page->cells[cellIndex(local)];
    const uint32_t flags=cell.surface>>24;
    if ((flags&NativeSolidCell::Occupied)==0) return std::nullopt;
    if (occupancy) {
        cell.surface|=16u<<24;
        return NativeVoxelQueryHit{index,unsignedCoordinates(coordinate),cell,float(cut),true};
    }
    if ((flags&(NativeSolidCell::Thin|NativeSolidCell::Glass))!=0) return std::nullopt;
    if(flags&NativeSolidCell::HeightPatch) {
        for(size_t axis=0;axis<3;++axis)point[axis]=point[axis]/size-double(coordinate[axis]);
        if(heightOffset(heightCoefficients(cell),point)>0.)return {};
    } else if ((flags&NativeSolidCell::Contour)!=0) {
        for (size_t axis=0;axis<3;++axis) point[axis]-=(double(coordinate[axis])+.5)*size;
        if (dot(cellNormal(cell),point)>cell.plane) return std::nullopt;
    }
    cell.surface|=16u<<24;
    return NativeVoxelQueryHit{index,unsignedCoordinates(coordinate),cell,float(cut),true};
}

bool patchCovers(const NativeSolidDisplayPatch& patch,const Ray& ray,const Walk& walk,double distance,double size) {
    const auto hit=pointAt(ray,distance);
    const auto axis=patch.projectionAxis();
    const auto normalized=[&](size_t coordinate) {return std::clamp(hit[coordinate]/size-walk.cell[coordinate],0.,1.);};
    const double u=normalized(axis==0?1:0),v=normalized(axis==2?1:2);
    const auto bound=[&](uint32_t shift){return double((patch.bounds>>shift)&255u)/255.;};
    if(u<bound(0)||u>bound(16)||v<bound(8)||v>bound(24))return false;
    const uint32_t bit=std::min(7u,uint32_t(v*8.))*8u+std::min(7u,uint32_t(u*8.));
    return (patch.mask[bit>>5u]&(1u<<(bit&31u)))!=0;
}

bool continuesAtEdge(uint32_t segments,const Ray& ray,const Walk& walk,double distance,double size) {
    const auto p=pointAt(ray,distance);
    const double x=p[0]/size-walk.cell[0],z=p[2]/size-walk.cell[2];
    const auto has=[&](uint32_t face,double across) {
        const auto part=std::min(7u,uint32_t(std::clamp(across,0.,1.)*8.));
        return (segments&(1u<<(face*8u+part)))!=0u;
    };
    constexpr double epsilon=.004;
    return (x<=epsilon&&has(0,z))||(x>=1.-epsilon&&has(1,z))||
        (z<=epsilon&&has(2,x))||(z>=1.-epsilon&&has(3,x));
}

std::optional<double> intersectCell(const Ray& ray,const NativeSolidCell& cell,
                                    const NativeSolidDisplayPatch& patch,const Walk& walk,double end,double size) {
    const uint32_t flags=cell.surface>>24;
    const bool bounded=(patch.mask[0]|patch.mask[1])!=0;
    const bool thin=bounded||(flags&(NativeSolidCell::Thin|NativeSolidCell::Glass))!=0;
    if ((flags&(NativeSolidCell::Occupied|NativeSolidCell::Thin))==0 || end<=walk.distance)
        return std::nullopt;
    if ((flags&NativeSolidCell::Contour)==0) {
        if (!thin && (flags&NativeSolidCell::Occupied)!=0) return walk.distance;
        return std::nullopt;
    }
    auto point=pointAt(ray,walk.distance);
    if(flags&NativeSolidCell::HeightPatch) {
        DVec step{};
        for(size_t i=0;i<3;++i) {
            point[i]=point[i]/size-double(walk.cell[i]);
            step[i]=ray.direction[i]*(end-walk.distance)/size;
        }
        if(const auto t=intersectHeight(cell,point,step))return walk.distance+*t*(end-walk.distance);
        return {};
    }
    for (size_t axis=0;axis<3;++axis) point[axis]-=(double(walk.cell[axis])+.5)*size;
    const auto normal=cellNormal(cell);
    const double offset=dot(normal,point)-cell.plane,speed=dot(normal,ray.direction);
    if (!thin && offset<=0) return walk.distance;
    if (std::abs(speed)<1.e-9 || (!thin && speed>=0)) return std::nullopt;
    const double travel=-offset/speed;
    const double tolerance=size*1.e-4, length=end-walk.distance;
    const double hit=walk.distance+std::clamp(travel,0.,length);
    if (travel<-tolerance || travel>length+tolerance) {
        const double extra=std::max(-travel,travel-length);
        // Quantized planes in adjacent visual cells can leave a grazing ray
        // between two intervals. Repair only a certified shared edge.
        if(!patch.continuation||ray.direction[1]>=-.04||speed>=-.04||
           extra>.25*size||extra*-speed>.024*size||
           !continuesAtEdge(patch.continuation,ray,walk,hit,size)||
           (bounded&&!patchCovers(patch,ray,walk,hit,size)))return std::nullopt;
        const auto inset=std::min(size*.001,length*.5);
        return hit+(travel<0.?inset:-inset);
    }
    if(bounded&&!patchCovers(patch,ray,walk,hit,size))return std::nullopt;
    return hit;
}

std::optional<NativeVoxelQueryHit> traceInstance(
    const NativeSolidInstance& instance,size_t index,const NativeVoxelQueryRay& world,
    const std::optional<NativeVoxelQuerySection>& section,double maximum) {
    const double size=instance.cellSize;
    const IVec dimensions{instance.dimensions[0],instance.dimensions[1],instance.dimensions[2]};
    if (!(size>0) || *std::min_element(dimensions.begin(),dimensions.end())<=0) return std::nullopt;
    const auto local=localRay(instance.pose,instance.origin,world);
    if (!local) return std::nullopt;
    const auto& ray=*local;
    double begin=world.nearDistance,end=maximum;
    if (!intersectGrid(ray,dimensions,size,begin,end)) return std::nullopt;
    IVec brickDimensions{};
    for (size_t axis=0;axis<3;++axis) brickDimensions[axis]=(dimensions[axis]+edge-1)/edge;
    std::optional<NativeVoxelQueryHit> cap;
    if (section && section->object==instance.object) {
        const DVec normal{section->normal[0],section->normal[1],section->normal[2]};
        const DVec objectOrigin{ray.origin[0]+instance.origin[0],ray.origin[1]+instance.origin[1],
                                ray.origin[2]+instance.origin[2]};
        const double speed=dot(normal,ray.direction),side=dot(normal,objectOrigin)-section->distance;
        if (std::abs(speed)<=parallelTolerance) {
            if (side<0) return std::nullopt;
        } else {
            const double cut=-side/speed;
            if (cut>=begin && cut<end) cap=sampleCap(instance,index,dimensions,brickDimensions,ray,cut,normal,section->occupancy);
            if (speed>0) begin=std::max(begin,cut);
            if (speed<0 || cap) end=std::min(end,cut);
            if (end<=begin) return cap;
        }
    }
    auto brick=startWalk(ray,size*edge,brickDimensions,begin);
    while (inside(brick.cell,brickDimensions) && brick.distance<end) {
        const double brickEnd=std::min(nextBoundary(brick),end);
        if (const auto* page=readBrick(instance,brickDimensions,brick.cell);page && brickEnd>brick.distance) {
            Ray brickRay=ray;
            IVec first{},available{};
            for (size_t axis=0;axis<3;++axis) {
                first[axis]=brick.cell[axis]*edge;
                available[axis]=std::min(edge,dimensions[axis]-first[axis]);
                brickRay.origin[axis]-=first[axis]*size;
            }
            auto walk=startWalk(brickRay,size,available,brick.distance);
            while (inside(walk.cell,available) && walk.distance<brickEnd) {
                const auto at=cellIndex(walk.cell);
                const double next=nextBoundary(walk);
                const auto& display=page->displayCells;
                const auto patch=display.empty()?NativeSolidDisplayPatch{}:std::bit_cast<NativeSolidDisplayPatch>(display[at]);
                const auto* selected=&page->cells[at];
                const double interval=std::min(next,brickEnd);
                auto hit=intersectCell(brickRay,*selected,patch,walk,interval,size);
                for(uint32_t layer=0;layer<patch.layerCount();++layer) {
                    const auto extra=patch.firstLayer+2*layer;
                    const auto layerPatch=std::bit_cast<NativeSolidDisplayPatch>(display[extra+1]);
                    const auto distance=intersectCell(brickRay,display[extra],layerPatch,walk,interval,size);
                    if(distance&&(!hit||*distance<*hit)) {
                        hit=distance;
                        selected=&display[extra];
                    }
                }
                if (hit && *hit<end) {
                    const IVec coordinate{first[0]+walk.cell[0],first[1]+walk.cell[1],first[2]+walk.cell[2]};
                    return NativeVoxelQueryHit{index,unsignedCoordinates(coordinate),*selected,float(*hit),false};
                }
                if (next>=brickEnd) break;
                advance(walk,next);
            }
        }
        if (brickEnd>=end) break;
        advance(brick,brickEnd);
    }
    return cap;
}

}

std::optional<NativeVec3> nativeOccupiedSpan(const NativeSolidInstance& instance,
                                             std::array<uint32_t,3> coordinate) {
    if(!(instance.cellSize>0.f)||!std::isfinite(instance.cellSize))return {};
    IVec dimensions{},bricks{},start{};
    for(size_t i=0;i<3;++i) {
        dimensions[i]=instance.dimensions[i];
        bricks[i]=(dimensions[i]+edge-1)/edge;
        start[i]=coordinate[i];
    }
    const auto occupied=[&](IVec p) {
        if(!inside(p,dimensions))return false;
        const auto* page=readBrick(instance,bricks,{p[0]/edge,p[1]/edge,p[2]/edge});
        if(!page)return false;
        const auto& cell=page->cells[cellIndex({p[0]%edge,p[1]%edge,p[2]%edge})];
        return ((cell.surface>>24)&NativeSolidCell::Occupied)!=0;
    };
    if(!occupied(start))return {};
    NativeVec3 result{};
    for(size_t axis=0;axis<3;++axis) {
        uint32_t count=1;
        for(int step:{-1,1}) {
            auto p=start;
            for(p[axis]+=step;occupied(p);p[axis]+=step)++count;
        }
        result[axis]=instance.cellSize*float(count);
    }
    return result;
}

std::optional<NativeVoxelQueryHit> nativeQuerySolid(
    const NativeVoxelScene& scene,const NativeVoxelQueryRay& ray,
    std::optional<NativeVoxelQuerySection> section,std::span<const std::string> surfaceFallbacks) {
    if (!std::isfinite(ray.nearDistance) || !std::isfinite(ray.farDistance) ||
        ray.nearDistance<0 || ray.farDistance<=ray.nearDistance) return std::nullopt;
    const auto directionLength=std::hypot(ray.direction[0],ray.direction[1],ray.direction[2]);
    if(!(directionLength>0)||!std::isfinite(directionLength))return std::nullopt;
    if (section) {
        const double length=std::hypot(section->normal[0],section->normal[1],section->normal[2]);
        if (!(length>0) || !std::isfinite(length) || !std::isfinite(section->distance)) return std::nullopt;
        for (auto& value:section->normal) value=float(value/length);
        section->distance=float(section->distance/length);
    }
    std::optional<NativeVoxelQueryHit> result;
    const auto usedFallback=[&](const std::string& object){
        return std::find(surfaceFallbacks.begin(),surfaceFallbacks.end(),object)!=surfaceFallbacks.end();
    };
    float limit=ray.farDistance;
    for (size_t index=0;index<scene.solids.size();++index) {
        const auto& instance=scene.solids[index];
        if(usedFallback(instance.object))continue;
        auto hit=traceInstance(instance,index,ray,section,limit);
        if (!hit || hit->distance>=limit) continue;
        limit=hit->distance;
        result=std::move(hit);
    }
    // A pick describes the solid actually shown. A compatibility surface may
    // hide the hit, so report an unresolved read instead of a hidden voxel.
    if(result&&!surfaceFallbacks.empty())for(const auto& draw:scene.draws)
        if(usedFallback(draw.object)&&surfaceMayHideHit(scene,draw,ray,limit))return std::nullopt;
    return result;
}

}
