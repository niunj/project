#include <vsgraysim/view_runtime/PageDemand.h>
#include <vsgraysim/render/NativeEarth.h>

#include <vsgraysim/render/VoxelTaskScheduler.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <deque>
#include <vsgraysim/scene_runtime/NativeEarthDemand.h>
#include <vsgraysim/scene_runtime/NativeEarthColumns.h>
#include <numbers>
#include <queue>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

namespace vsgraysim::render {
namespace {
using Vector=NativeEarthVector;
constexpr double earthA=6378137.0;
constexpr double eccentricity2=.0066943799901413165;
const double earthB=earthA*std::sqrt(1.-eccentricity2);
constexpr uint32_t addressLimit=NativeEarthAddress::maximumLevel;
constexpr uint32_t sampleLimit=256;
constexpr uint32_t curvatureSegments=96;
constexpr auto missing=std::numeric_limits<uint32_t>::max();

double radians(double degrees) {return degrees*std::numbers::pi/180.;}

bool finite(const auto& vector) {
    return std::all_of(vector.begin(),vector.end(),[](auto x){return std::isfinite(x);});
}

Vector add(const Vector& a,const Vector& b) {
    return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};
}

Vector subtract(const Vector& a,const Vector& b) {
    return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};
}

Vector scale(const Vector& a,double factor) {
    return {a[0]*factor,a[1]*factor,a[2]*factor};
}

double dot(const Vector& a,const Vector& b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}

Vector cross(const Vector& a,const Vector& b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}

double length(const Vector& vector) {
    return std::sqrt(dot(vector,vector));
}

Vector geodeticNormal(double latitude,double longitude) {
    if(std::abs(latitude)==90.)return {0.,0.,std::copysign(1.,latitude)};
    const auto lat=radians(latitude),lon=radians(std::remainder(longitude,360.));
    return {std::cos(lat)*std::cos(lon),std::cos(lat)*std::sin(lon),std::sin(lat)};
}

Vector rotateToLocal(const NativeEarthChart& chart,const Vector& ecef) {
    return {dot(ecef,chart.east),dot(ecef,chart.up),dot(ecef,chart.south)};
}

NativeVec3 asFloat(const Vector& value) {
    return {float(value[0]),float(value[1]),float(value[2])};
}

Vector asDouble(const NativeVec3& value) {
    return {value[0],value[1],value[2]};
}

NativeMatrix poseInChart(const NativeEarthChart& tile,const NativeEarthChart& view) {
    const auto x=rotateToLocal(view,tile.east),y=rotateToLocal(view,tile.up),z=rotateToLocal(view,tile.south);
    const auto offset=view.toLocal(tile.origin);
    return {float(x[0]),float(x[1]),float(x[2]),0.f,float(y[0]),float(y[1]),float(y[2]),0.f,
        float(z[0]),float(z[1]),float(z[2]),0.f,float(offset[0]),float(offset[1]),float(offset[2]),1.f};
}

struct Bounds {
    Vector center, half;
};

Bounds tileBounds(const NativeEarthRegion& region,const std::array<double,2>& height) {
    const double inf=std::numeric_limits<double>::infinity();
    Vector low{inf,inf,inf},high{-inf,-inf,-inf};
    // For this height interval, radial distance decreases away from the
    // equator and z is monotonic in latitude. The longitude axes supply the
    // remaining ECEF extrema, including tiles against the poles/date line.
    const auto latitudes=std::array{region.north,region.south,
        std::clamp(0.,region.south,region.north)};
    const auto longitudes=std::array{region.west,region.east,
        std::clamp(-90.,region.west,region.east),std::clamp(0.,region.west,region.east),
        std::clamp(90.,region.west,region.east)};
    for(auto lat:latitudes)for(auto lon:longitudes)for(auto h:height) {
        const auto point=nativeEarthEcef(lat,lon,h);
        for(size_t i=0;i<3;++i) {
            low[i]=std::min(low[i],point[i]);
            high[i]=std::max(high[i],point[i]);
        }
    }
    return {scale(add(low,high),.5),add(scale(subtract(high,low),.5),{.05,.05,.05})};
}

std::array<double,2> heightBounds(const NativeEarthTileSource& source,NativeEarthAddress address) {
    const auto fromSource=source.heightBounds(address);
    if(fromSource&&finite(*fromSource)&&(*fromSource)[0]>=-100000.&&
       (*fromSource)[1]<=100000.&&(*fromSource)[0]<=(*fromSource)[1])return *fromSource;
    return {-100000.,100000.};
}

struct Plane {
    Vector normal;
    double distance;
};

std::array<Plane,6> frustumPlanes(const NativeMatrix& viewProjection,const NativeEarthChart& chart) {
    const auto plane=[&](int row,int w,float sign) {
        const auto coefficient=[&](int column) {
            return double(viewProjection[column*4+row])*sign+
                (w>=0?double(viewProjection[column*4+w]):0.);
        };
        auto direction=add(add(scale(chart.east,coefficient(0)),scale(chart.up,coefficient(1))),
                           scale(chart.south,coefficient(2)));
        return Plane{direction,coefficient(3)};
    };
    return {plane(0,3,1.f),plane(0,3,-1.f),plane(1,3,1.f),plane(1,3,-1.f),
            plane(2,-1,1.f),plane(2,3,-1.f)};
}

bool outsideFrustum(const Bounds& box,const NativeEarthChart& chart,const std::array<Plane,6>& planes) {
    const auto relative=subtract(box.center,chart.origin);
    for(const auto& plane:planes) {
        const Vector positive{std::abs(plane.normal[0]),std::abs(plane.normal[1]),std::abs(plane.normal[2])};
        const auto extent=dot(positive,box.half);
        if(dot(plane.normal,relative)+plane.distance+extent < -1.e-3*length(plane.normal))return true;
    }
    return false;
}

bool behindHorizon(const Bounds& box,const Vector& eye) {
    // The ellipsoid's blocking cone is a sphere cone after axis scaling.
    // Reject only when an enclosing tile sphere is wholly inside that cone
    // and behind the tangent plane. Elevated surfaces remain visible.
    const auto scaleAxes=[](const Vector& vector) {
        // The inner ellipsoid is deliberately lowered so negative elevations
        // and void margins cannot over-occlude a resolved tile.
        return Vector{vector[0]/(earthA-12000.),vector[1]/(earthA-12000.),vector[2]/(earthB-12000.)};
    };
    const auto origin=scaleAxes(eye);
    const auto distance=length(origin);
    if(distance<=1.)return false;
    const auto axis=scale(origin,-1./distance);
    const auto delta=subtract(scaleAxes(box.center),origin);
    const auto axial=dot(delta,axis);
    const auto radius=length(scaleAxes(box.half));
    if(axial-radius<=distance-1./distance)return false;
    const auto perpendicular=length(subtract(delta,scale(axis,axial)));
    const auto sine=1./distance,cosine=std::sqrt(std::max(0.,1.-sine*sine));
    return perpendicular*cosine-axial*sine < -radius;
}

double distanceTo(const Bounds& box,const Vector& position) {
    const auto delta=subtract(position,box.center);
    Vector outside{};
    for(size_t i=0;i<outside.size();++i)outside[i]=std::max(0.,std::abs(delta[i])-box.half[i]);
    return std::max(1.,length(outside));
}

std::array<NativeEarthAddress,4> children(NativeEarthAddress address) {
    const auto level=address.level+1,x=2*address.x,y=2*address.y;
    return {{{level,x,y},{level,x+1,y},{level,x,y+1},{level,x+1,y+1}}};
}

std::string drawName(NativeEarthAddress address) {
    return "earth/"+std::to_string(address.level)+"/"+std::to_string(address.x)+"/"+std::to_string(address.y);
}

void validateTile(const NativeEarthTile& tile) {
    const auto minimum=tile.layout==NativeEarthHeightLayout::GridVertices?2u:1u;
    if(tile.width<minimum||tile.height<minimum||tile.width>sampleLimit||tile.height>sampleLimit||
       tile.heights.size()!=size_t(tile.width)*tile.height||
       std::any_of(tile.heights.begin(),tile.heights.end(),[](float value) {
           return std::isinf(value)||std::abs(value)>100000.f;
       }))throw std::invalid_argument("invalid native Earth elevation page");
    const auto& imagery=tile.imagery;
    if((imagery.width||imagery.height||!imagery.rgba.empty())&&
       (!imagery.width||!imagery.height||imagery.width>16384||imagery.height>16384||
        imagery.rgba.size()!=4ULL*imagery.width*imagery.height))
        throw std::invalid_argument("invalid native Earth imagery page");
    if(tile.columnOffsets.empty()) {
        if(!tile.occupiedRuns.empty())throw std::invalid_argument("native Earth occupancy page is missing its column table");
        return;
    }
    if(tile.layout!=NativeEarthHeightLayout::CellCenters||tile.columnOffsets.size()!=tile.heights.size()+1||
       tile.columnOffsets.front()!=0||tile.columnOffsets.back()!=tile.occupiedRuns.size())
        throw std::invalid_argument("invalid native Earth occupancy table");
    for(size_t i=0;i<tile.heights.size();++i) {
        const auto first=tile.columnOffsets[i],end=tile.columnOffsets[i+1];
        if(first>end||end>tile.occupiedRuns.size()||end-first>32)
            throw std::invalid_argument("invalid native Earth occupancy range");
        if(first==end) {
            if(!std::isnan(tile.heights[i]))throw std::invalid_argument("unoccupied Earth column has a terrain surface");
            continue;
        }
        for(size_t run=first;run<end;++run) {
            const auto& range=tile.occupiedRuns[run];
            if(!finite(range)||range[0]<-100000.f||range[1]>100000.f||range[0]>=range[1]||
               (run>first&&range[0]<=tile.occupiedRuns[run-1][1]))
                throw std::invalid_argument("invalid native Earth occupied interval");
        }
        if(tile.occupiedRuns[end-1][1]!=tile.heights[i])throw std::invalid_argument("native Earth surface disagrees with occupancy");
    }
}

enum Edge : uint32_t { West,East,North,South };

struct NeighborTile {
    NativeEarthAddress address;
    std::shared_ptr<const NativeEarthTile> tile;
};
using NeighborTiles=std::array<NeighborTile,4>;

std::array<uint32_t,2> gridResolution(NativeEarthAddress address,const NativeEarthTile& tile) {
    const auto minimum=std::max(1u,curvatureSegments>>std::min(address.level,16u));
    return {std::max(minimum,tile.width-1),std::max(minimum,tile.height-1)};
}

struct SurveySea {
    NativeEarthChart chart;
    double radius, height, eastCurvature, northCurvature, sine, cosine;
    std::array<float,2> slope;
    bool operator==(const SurveySea&) const=default;

    bool contains(const NativeEarthChart& tile,NativeVec3 local,double tolerance) const {
        const auto p=chart.toLocal(tile.toEcef(asDouble(local)));
        if(std::max(std::abs(p[0]),std::abs(p[2]))>=radius)return false;
        const auto east=cosine*p[0]-sine*p[2];
        const auto south=sine*p[0]+cosine*p[2];
        const auto datum=height+slope[0]*p[0]+slope[1]*p[2]
            -.5*(eastCurvature*east*east+northCurvature*south*south);
        return std::abs(p[1]-datum)<=tolerance;
    }
};

class EarthSurfaceBuilder {
public:
    EarthSurfaceBuilder(NativeEarthAddress address,const NativeEarthTile& tile,const NeighborTiles& neighbors,
             const std::optional<SurveySea>& sea,bool columns)
        :region(nativeEarthRegion(address)),
         chart(nativeEarthChart({.5*(region.north+region.south),.5*(region.west+region.east),0.,0.})),
         tile_(tile),level_(address.level) {
        validateTile(tile_);
        const auto minimum=std::max(1u,curvatureSegments>>std::min(address.level,16u));
        if(tile_.layout==NativeEarthHeightLayout::GridVertices) {
            const auto [nx,ny]=gridResolution(address,tile_);
            buildGrid(nx,ny,neighbors,sea,columns);
        } else if(tile_.columnOffsets.empty()) {
            buildColumns((minimum+tile_.width-1)/tile_.width,(minimum+tile_.height-1)/tile_.height);
        } else {
            if(columns&&!sea)buildBricks();
            if(!this->columns)buildVolume((minimum+tile_.width-1)/tile_.width,(minimum+tile_.height-1)/tile_.height);
        }
    }

    const NativeEarthRegion region;
    const NativeEarthChart chart;
    NativeGeometryPage geometry;
    std::shared_ptr<const NativeSolidInstance> columns;
    std::shared_ptr<const NativeEarthDemand::Grid> gridSource;
    std::optional<size_t> firstSkirtVertex;
    bool directSea=false;
private:
    const NativeEarthTile& tile_;
    uint32_t level_;
    struct Site {Vector base,up;};
    std::vector<Site> sites_;
    uint32_t nx_=0,ny_=0;

    float height(uint32_t x,uint32_t y) const {return tile_.heights[size_t(y)*tile_.width+x];}

    static float sampledHeight(const NativeEarthTile& tile,double u,double v) {
        const auto x=std::clamp(u,0.,1.)*(tile.width-1),y=std::clamp(v,0.,1.)*(tile.height-1);
        const auto ix=std::min(uint32_t(x),tile.width-2),iy=std::min(uint32_t(y),tile.height-2);
        const auto fx=x-ix,fy=y-iy;
        const auto sample=[&](uint32_t col,uint32_t row){return tile.heights[size_t(row)*tile.width+col];};
        const std::array values{sample(ix,iy),sample(ix+1,iy),sample(ix,iy+1),sample(ix+1,iy+1)};
        const std::array weights{(1.-fx)*(1.-fy),fx*(1.-fy),(1.-fx)*fy,fx*fy};
        double result=0.;
        for(size_t i=0;i<values.size();++i) {
            if(weights[i]<=1.e-12)continue;
            if(!std::isfinite(values[i]))return std::numeric_limits<float>::quiet_NaN();
            result+=weights[i]*values[i];
        }
        return float(result);
    }

    bool matchEdge(const NeighborTile& neighbor) const {
        if(!neighbor.tile)return false;
        if(neighbor.address.level<level_)return true;
        const auto localSource=tile_.elevationSourceLevel,adjacentSource=neighbor.tile->elevationSourceLevel;
        return neighbor.address.level==level_&&localSource!=UINT32_MAX&&adjacentSource!=UINT32_MAX&&
            adjacentSource<localSource;
    }

    void matchBorderNormals(const std::vector<uint32_t>& grid,uint32_t nx,uint32_t ny,const NeighborTiles& neighbors) {
        constexpr auto noHeight=std::numeric_limits<float>::quiet_NaN();
        const auto point=[&](double u,double v,double height) {
            return nativeEarthEcef(std::lerp(region.north,region.south,v),std::lerp(region.west,region.east,u),height);
        };
        const auto adjacent=[&](Edge edge,double u,double v) {
            const auto& neighbor=neighbors[edge];
            const auto sameSource=!neighbor.tile||neighbor.tile->elevationSourceLevel==tile_.elevationSourceLevel;
            return neighbor.tile&&neighbor.address.level==level_&&sameSource?sampledHeight(*neighbor.tile,u,v):noHeight;
        };
        const auto value=[&](double u,double v) {
            if(u<0.)return adjacent(West,u+1.,v);
            if(u>1.)return adjacent(East,u-1.,v);
            if(v<0.)return adjacent(North,u,v+1.);
            if(v>1.)return adjacent(South,u,v-1.);
            return sampledHeight(tile_,u,v);
        };
        const double du=1./nx,dv=1./ny;
        const auto update=[&](uint32_t x,uint32_t y) {
            const auto id=grid[size_t(y)*(nx+1)+x];
            if(id==missing)return;
            const double u=double(x)/nx,v=double(y)/ny;
            const std::array heights{value(u-du,v),value(u+du,v),value(u,v-dv),value(u,v+dv)};
            if(!std::all_of(heights.begin(),heights.end(),[](float a){return std::isfinite(a);}))return;
            const auto east=subtract(point(u+du,v,heights[1]),point(u-du,v,heights[0]));
            const auto south=subtract(point(u,v+dv,heights[3]),point(u,v-dv,heights[2]));
            const auto normal=cross(south,east);
            const double size=length(normal);
            if(size>1.e-9)geometry.vertices[id].normal=asFloat(rotateToLocal(chart,scale(normal,1./size)));
        };
        for(uint32_t y=0;y<=ny;++y){update(0,y);update(nx,y);}
        for(uint32_t x=1;x<nx;++x){update(x,0);update(x,ny);}
    }

    std::optional<Vector> matchingEdgePosition(Edge edge,double along,const NeighborTile& neighbor) const {
        const auto& coarse=*neighbor.tile;
        const auto bounds=nativeEarthRegion(neighbor.address);
        const auto [nx,ny]=gridResolution(neighbor.address,coarse);
        const bool vertical=edge==West||edge==East;
        const auto segments=vertical?ny:nx;
        const auto coordinate=vertical?
            (bounds.north-std::lerp(region.north,region.south,along))/(bounds.north-bounds.south):
            (std::lerp(region.west,region.east,along)-bounds.west)/(bounds.east-bounds.west);
        const double sample=std::clamp(coordinate,0.,1.)*segments;
        const auto lo=std::min(uint32_t(sample),segments-1);
        const auto endpoint=[&](uint32_t index) -> std::optional<Vector> {
            const double offset=double(index)/segments;
            const auto u=vertical?double(edge==West):offset;
            const auto v=vertical?offset:double(edge==North);
            const auto h=sampledHeight(coarse,u,v);
            if(!std::isfinite(h))return std::nullopt;
            return nativeEarthEcef(std::lerp(bounds.north,bounds.south,v),std::lerp(bounds.west,bounds.east,u),h);
        };
        const auto a=endpoint(lo),b=endpoint(lo+1);
        if(!a||!b)return std::nullopt;
        // Position on the coarse rendered segment in ECEF, including its
        // chord. Interpolating only height leaves a geometric crack at a T-junction.
        return chart.toLocal(add(*a,scale(subtract(*b,*a),sample-lo)));
    }

    void prepareSites(uint32_t nx,uint32_t ny) {
        nx_=nx;ny_=ny;
        sites_.reserve((size_t(nx)+1)*(ny+1));
        std::vector<std::array<double,2>> longitude(nx+1);
        for(uint32_t x=0;x<=nx;++x) {
            const auto angle=radians(std::remainder(std::lerp(region.west,region.east,double(x)/nx),360.));
            longitude[x]={std::cos(angle),std::sin(angle)};
        }
        for(uint32_t y=0;y<=ny;++y) {
            const auto latitude=std::lerp(region.north,region.south,double(y)/ny);
            const auto axis=geodeticNormal(latitude,0.);
            const auto radius=earthA/std::sqrt(1.-eccentricity2*axis[2]*axis[2]);
            for(const auto& lon:longitude) {
                const Vector normal{axis[0]*lon[0],axis[0]*lon[1],axis[2]};
                const Vector point{radius*normal[0],radius*normal[1],radius*(1.-eccentricity2)*normal[2]};
                sites_.push_back({chart.toLocal(point),rotateToLocal(chart,normal)});
            }
        }
    }

    Vector position(uint32_t x,uint32_t y,double h) const {
        const auto& site=sites_[size_t(y)*(nx_+1)+x];
        return add(site.base,scale(site.up,h));
    }

    uint32_t vertex(uint32_t x,uint32_t y,double h) {
        const auto& site=sites_[size_t(y)*(nx_+1)+x];
        geometry.vertices.push_back({asFloat(position(x,y,h)),asFloat(site.up),{float(x)/nx_,float(y)/ny_}});
        return uint32_t(geometry.vertices.size()-1);
    }

    void face(uint32_t a,uint32_t b,uint32_t c) {
        if(a==missing||b==missing||c==missing)return;
        const auto ab=subtract(asDouble(geometry.vertices[b].position),asDouble(geometry.vertices[a].position));
        const auto ac=subtract(asDouble(geometry.vertices[c].position),asDouble(geometry.vertices[a].position));
        if(length(cross(ab,ac))<=1.e-10)return;
        geometry.indices.insert(geometry.indices.end(),{a,b,c});
    }

    void wall(uint32_t x0,uint32_t y0,uint32_t x1,uint32_t y1,double top0,double top1,double base0,double base1) {
        const auto a=vertex(x0,y0,top0),b=vertex(x1,y1,top1);
        const auto c=vertex(x0,y0,base0),d=vertex(x1,y1,base1);
        const auto ab=subtract(asDouble(geometry.vertices[b].position),asDouble(geometry.vertices[a].position));
        const auto down=subtract(asDouble(geometry.vertices[c].position),asDouble(geometry.vertices[a].position));
        const auto normal=cross(down,ab);
        const auto size=length(normal);
        if(size<=1.e-10) {
            geometry.vertices.resize(a);
            return;
        }
        const auto n=asFloat(scale(normal,1./size));
        for(auto i:{a,b,c,d})geometry.vertices[i].normal=n;
        face(a,c,b);face(b,c,d);
    }

    double skirtDepth(uint32_t nx,uint32_t ny) const {
        const auto arc=std::max(radians(region.east-region.west)/nx,radians(region.north-region.south)/ny);
        // Include the coarser neighbour's chord error and a terrain margin.
        return std::max(2.,earthA*(1.-std::cos(2.*arc))+.045*earthA*arc);
    }

    void buildGrid(uint32_t nx,uint32_t ny,const NeighborTiles& neighbors,const std::optional<SurveySea>& sea,bool allowColumns) {
        const auto gridHeight=[&](uint32_t x,uint32_t y) {
            if(nx==tile_.width-1&&ny==tile_.height-1)return height(x,y);
            return sampledHeight(tile_,double(x)/nx,double(y)/ny);
        };
        prepareSites(nx,ny);
        const auto stride=size_t(nx)+1;
        struct EdgeSample {std::optional<Vector> position;double shift=0.;};
        std::array<std::vector<EdgeSample>,4> edgeSamples;
        for(const auto edge:{West,East,North,South}) {
            const auto& neighbor=neighbors[edge];
            if(!matchEdge(neighbor))continue;
            const bool vertical=edge==West||edge==East;
            const auto count=vertical?ny:nx;
            auto& samples=edgeSamples[edge];
            samples.resize(size_t(count)+1);
            for(uint32_t i=0;i<=count;++i) {
                const auto x=vertical?uint32_t(edge==East)*nx:i;
                const auto y=vertical?i:uint32_t(edge==South)*ny;
                const auto h=gridHeight(x,y);
                if(!std::isfinite(h))continue;
                auto& sample=samples[i];
                sample.position=matchingEdgePosition(edge,double(i)/count,neighbor);
                if(sample.position)sample.shift=dot(subtract(*sample.position,position(x,y,h)),sites_[size_t(y)*stride+x].up);
            }
        }
        std::vector<NativeVec3> samples;
        if(allowColumns)samples.resize(stride*(ny+1));
        else geometry.vertices.reserve(stride*(ny+1)+8ull*(nx+ny));
        std::vector<uint32_t> grid(stride*(ny+1),missing);
        for(uint32_t y=0;y<=ny;++y)for(uint32_t x=0;x<=nx;++x) {
            const auto h=gridHeight(x,y);
            if(!std::isfinite(h))continue;
            std::optional<Vector> boundary;
            double totalShift=0.,totalWeight=0.;
            const auto blend=[&](Edge edge,uint32_t along,uint32_t steps,uint32_t normalSegments) {
                // Match the shared edge exactly. Taper only the difference
                // into the fine DEM so a coarse/high-detail limit does
                // not form a terrace one cell behind the aligned edge.
                const auto width=std::max(2u,normalSegments/8);
                const auto& samples=edgeSamples[edge];
                if(samples.empty()||steps>=width||!samples[along].position)return;
                const auto& sample=samples[along];
                if(!steps&&!boundary)boundary=sample.position;
                const auto u=double(steps)/width;
                const auto weight=1.-u*u*(3.-2.*u);
                totalShift+=sample.shift*weight;
                totalWeight+=weight;
            };
            blend(West,y,x,nx);
            blend(East,y,nx-x,nx);
            blend(North,x,y,ny);
            blend(South,x,ny-y,ny);
            const auto value=h+totalShift/std::max(1.,totalWeight);
            const auto at=size_t(y)*stride+x;
            if(allowColumns) {
                samples[at]=asFloat(boundary?*boundary:position(x,y,value));
                grid[at]=uint32_t(at);
            } else {
                grid[at]=vertex(x,y,value);
                if(boundary)geometry.vertices[grid[at]].position=asFloat(*boundary);
            }
        }
        if(allowColumns) {
            const bool complete=std::find(grid.begin(),grid.end(),missing)==grid.end();
            const auto water=[&](NativeVec3 p){return sea->contains(chart,p,tile_.flattenedSeaToleranceM);};
            if(complete&&(!sea||std::none_of(samples.begin(),samples.end(),water))) {
                columns=detail::earthColumns(tile_,samples,&gridSource);
                if(columns)return;
            }
            // The conservative path receives exactly the same edge samples.
            geometry.vertices.reserve(stride*(ny+1)+8ull*(nx+ny));
            for(size_t i=0;i<grid.size();++i)if(grid[i]!=missing) {
                grid[i]=uint32_t(geometry.vertices.size());
                geometry.vertices.push_back({samples[i],asFloat(sites_[i].up),{float(i%stride)/nx,float(i/stride)/ny}});
            }
        }
        // Test the actual stitched positions. Coarse neighbours may have
        // displaced the outer ring onto land even for a flat source DEM.
        if(sea&&!geometry.vertices.empty()&&std::all_of(geometry.vertices.begin(),geometry.vertices.end(),
                [&](const auto& v){return sea->contains(chart,v.position,tile_.flattenedSeaToleranceM);})) {
            geometry=NativeGeometryPage{};
            directSea=true;
            return;
        }
        geometry.indices.reserve(6ull*nx*ny+12ull*(nx+ny));
        for(uint32_t y=0;y<ny;++y)for(uint32_t x=0;x<nx;++x) {
            const auto id=size_t(y)*stride+x;
            const auto a=grid[id],b=grid[id+1],c=grid[id+stride],d=grid[id+stride+1];
            face(a,c,b);face(b,c,d);
        }
        std::vector<Vector> normals(geometry.vertices.size());
        for(size_t i=0;i<geometry.indices.size();i+=3) {
            const auto a=geometry.indices[i],b=geometry.indices[i+1],c=geometry.indices[i+2];
            const auto origin=asDouble(geometry.vertices[a].position);
            const auto normal=cross(subtract(asDouble(geometry.vertices[b].position),origin),
                                    subtract(asDouble(geometry.vertices[c].position),origin));
            for(auto index:{a,b,c})normals[index]=add(normals[index],normal);
        }
        for(size_t i=0;i<normals.size();++i)
            if(length(normals[i])>1.e-10)
                geometry.vertices[i].normal=asFloat(scale(normals[i],1./length(normals[i])));
        if(geometry.indices.empty())return;
        matchBorderNormals(grid,nx,ny,neighbors);
        firstSkirtVertex=geometry.vertices.size();
        const auto depth=skirtDepth(nx,ny);
        const auto border=[&](uint32_t x0,uint32_t y0,uint32_t x1,uint32_t y1) {
            const auto i0=size_t(y0)*stride+x0,i1=size_t(y1)*stride+x1;
            if(grid[i0]==missing||grid[i1]==missing)return;
            auto top0=geometry.vertices[grid[i0]],top1=geometry.vertices[grid[i1]];
            const auto a=uint32_t(geometry.vertices.size());
            auto bottom0=top0,bottom1=top1;
            bottom0.position=asFloat(subtract(asDouble(top0.position),scale(sites_[i0].up,depth)));
            bottom1.position=asFloat(subtract(asDouble(top1.position),scale(sites_[i1].up,depth)));
            // Keep this hidden transition surface consistent with the top
            // surface lighting when a nonresident adjacent page exposes it.
            geometry.vertices.insert(geometry.vertices.end(),{top0,top1,bottom0,bottom1});
            face(a,a+2,a+1);face(a+1,a+2,a+3);
        };
        for(uint32_t y=0;y<ny;++y) {
            border(0,y,0,y+1);border(nx,y+1,nx,y);
        }
        for(uint32_t x=0;x<nx;++x) {
            border(x+1,0,x,0);border(x,ny,x+1,ny);
        }
    }

    void buildColumns(uint32_t sx,uint32_t sy) {
        const auto nx=tile_.width*sx,ny=tile_.height*sy;
        prepareSites(nx,ny);
        const auto depth=skirtDepth(nx,ny);
        for(uint32_t j=0;j<ny;++j)for(uint32_t i=0;i<nx;++i) {
            const auto x=i/sx,y=j/sy;
            const auto h=height(x,y);
            if(!std::isfinite(h))continue;
            const auto a=vertex(i,j,h),b=vertex(i+1,j,h),c=vertex(i,j+1,h),d=vertex(i+1,j+1,h);
            face(a,c,b);face(b,c,d);
            const auto to=[&](uint32_t x0,uint32_t y0,uint32_t x1,uint32_t y1,double lower) {
                if(std::isfinite(lower)&&h>lower)wall(x0,y0,x1,y1,h,h,lower,lower);
            };
            if(i%sx==0)to(i,j,i,j+1,x?height(x-1,y):h-depth);
            if((i+1)%sx==0)to(i+1,j+1,i+1,j,x+1<tile_.width?height(x+1,y):h-depth);
            if(j%sy==0)to(i+1,j,i,j,y?height(x,y-1):h-depth);
            if((j+1)%sy==0)to(i,j+1,i+1,j+1,y+1<tile_.height?height(x,y+1):h-depth);
        }
    }

    std::span<const std::array<float,2>> runs(uint32_t x,uint32_t y) const {
        const auto column=size_t(y)*tile_.width+x;
        const auto first=tile_.columnOffsets[column],last=tile_.columnOffsets[column+1];
        return std::span(tile_.occupiedRuns).subspan(first,last-first);
    }

    void cap(uint32_t x,uint32_t y,float height,bool lower) {
        const auto a=vertex(x,y,height),b=vertex(x+1,y,height),c=vertex(x,y+1,height),d=vertex(x+1,y+1,height);
        if(lower) {
            for(auto id:{a,b,c,d})for(auto& v:geometry.vertices[id].normal)v=-v;
            face(a,b,c);face(b,d,c);
        } else {
            face(a,c,b);face(b,c,d);
        }
    }

    void buildBricks() {
        const auto layout=detail::earthVolumeLayout(tile_);
        if(!layout.levels)return;
        const auto nx=tile_.width,nz=tile_.height;
        const double step=tile_.occupiedStepM,top=layout.bottom+step*layout.levels;
        prepareSites(nx,nz);
        const auto start=position(0,0,layout.bottom),end=position(nx,nz,layout.bottom);
        const double dx=(end[0]-start[0])/nx,dz=(end[2]-start[2])/nz;
        // A single rigid chart cannot bend with the ellipsoid. Reject a
        // tile if either extreme would drift outside the fitting tolerance.
        bool fits=true;
        for(uint32_t z=0;z<=nz&&fits;++z)for(uint32_t x=0;x<=nx&&fits;++x)for(auto h:{layout.bottom,top}) {
            const auto p=position(x,z,h);
            if(std::abs(p[0]-start[0]-x*dx)>dx/32.||std::abs(p[2]-start[2]-z*dz)>dz/32.||
               std::abs(p[1]-h)>step/8.)fits=false;
        }
        sites_.clear();
        if(fits)columns=detail::earthVolume(tile_,{float(start[0]),float(layout.bottom),float(start[2])},
                                            float(dx),float(dz));
    }

    void buildVolume(uint32_t sx,uint32_t sy) {
        const auto nx=tile_.width*sx,ny=tile_.height*sy;
        prepareSites(nx,ny);
        const auto skirt=skirtDepth(nx,ny);
        for(uint32_t j=0;j<ny;++j)for(uint32_t i=0;i<nx;++i) {
            const auto x=i/sx,y=j/sy;
            const auto own=runs(x,y);
            if(own.empty())continue;
            for(const auto& interval:own) {
                cap(i,j,interval[1],false);
                cap(i,j,interval[0],true);
            }
            const auto between=[&](uint32_t x0,uint32_t y0,uint32_t x1,uint32_t y1,
                                   std::span<const std::array<float,2>> other,bool edge) {
                if(edge) {
                    // A tile edge has no authoritative neighbour at this LOD.
                    // Keep the existing top-edge skirt and expose separate
                    // elevated solids without closing their empty intervals.
                    const auto& base=own.front();
                    const auto lower=std::max(double(base[0]),double(base[1])-skirt);
                    wall(x0,y0,x1,y1,base[1],base[1],lower,lower);
                    for(const auto& interval:own.subspan(1))
                        wall(x0,y0,x1,y1,interval[1],interval[1],interval[0],interval[0]);
                    return;
                }
                for(const auto& interval:own) {
                    float next=interval[0];
                    for(const auto& neighbor:other) {
                        if(neighbor[1]<=next)continue;
                        if(neighbor[0]>=interval[1])break;
                        if(neighbor[0]>next)wall(x0,y0,x1,y1,neighbor[0],neighbor[0],next,next);
                        next=std::max(next,neighbor[1]);
                    }
                    if(next<interval[1])wall(x0,y0,x1,y1,interval[1],interval[1],next,next);
                }
            };
            const std::span<const std::array<float,2>> empty;
            if(i%sx==0)between(i,j,i,j+1,x?runs(x-1,y):empty,x==0);
            if((i+1)%sx==0)between(i+1,j+1,i+1,j,x+1<tile_.width?runs(x+1,y):empty,x+1==tile_.width);
            if(j%sy==0)between(i+1,j,i,j,y?runs(x,y-1):empty,y==0);
            if((j+1)%sy==0)between(i,j+1,i+1,j+1,y+1<tile_.height?runs(x,y+1):empty,y+1==tile_.height);
        }
    }
};

struct SurfaceMask {float west,east,north,south;};

struct Polygon {
    std::array<NativeSurfaceVertex,8> points;
    size_t size=0;
};

template<class Coordinate>
Polygon clipPlane(const Polygon& polygon,double value,bool greater,Coordinate coordinate) {
    Polygon result{};
    if(!polygon.size)return result;
    const auto inside=[&](double a){return greater?a>=value:a<=value;};
    auto previous=polygon.points[polygon.size-1];
    auto previousCoordinate=coordinate(previous);
    bool previousInside=inside(previousCoordinate);
    for(size_t i=0;i<polygon.size;++i) {
        const auto& next=polygon.points[i];
        const auto nextCoordinate=coordinate(next);
        const bool nextInside=inside(nextCoordinate);
        if(previousInside!=nextInside) {
            const auto t=float((value-previousCoordinate)/(nextCoordinate-previousCoordinate));
            NativeSurfaceVertex intersection;
            for(size_t lane=0;lane<3;++lane) {
                intersection.position[lane]=std::lerp(previous.position[lane],next.position[lane],t);
                intersection.normal[lane]=std::lerp(previous.normal[lane],next.normal[lane],t);
            }
            for(size_t lane=0;lane<2;++lane)intersection.uv[lane]=std::lerp(previous.uv[lane],next.uv[lane],t);
            result.points[result.size++]=intersection;
        }
        if(nextInside)result.points[result.size++]=next;
        previous=next;
        previousCoordinate=nextCoordinate;
        previousInside=nextInside;
    }
    return result;
}

Polygon clipUV(const Polygon& polygon,unsigned axis,float value,bool greater) {
    return clipPlane(polygon,value,greater,[axis](const auto& vertex){return vertex.uv[axis];});
}

void appendPolygon(NativeGeometryPage& mesh,const Polygon& polygon) {
    if(polygon.size<3)return;
    const auto first=uint32_t(mesh.vertices.size());
    const auto origin=asDouble(polygon.points[0].position);
    bool added=false;
    for(uint32_t i=1;i+1<polygon.size;++i) {
        const auto a=subtract(asDouble(polygon.points[i].position),origin);
        const auto b=subtract(asDouble(polygon.points[i+1].position),origin);
        if(length(cross(a,b))<=1.e-10)continue;
        mesh.indices.insert(mesh.indices.end(),{first,first+i,first+i+1});
        added=true;
    }
    if(added)mesh.vertices.insert(mesh.vertices.end(),polygon.points.begin(),polygon.points.begin()+polygon.size);
}

void excludeSurface(NativeGeometryPage& mesh,const SurfaceMask& mask) {
    NativeGeometryPage kept;
    kept.vertices.reserve(mesh.vertices.size());
    kept.indices.reserve(mesh.indices.size());
    std::vector<uint32_t> retained(mesh.vertices.size(),missing);
    for(size_t i=0;i<mesh.indices.size();i+=3) {
        const auto a=mesh.indices[i],b=mesh.indices[i+1],c=mesh.indices[i+2];
        const Polygon triangle{{mesh.vertices[a],mesh.vertices[b],mesh.vertices[c]},3};
        const auto [west,east]=std::minmax({triangle.points[0].uv[0],triangle.points[1].uv[0],triangle.points[2].uv[0]});
        const auto [north,south]=std::minmax({triangle.points[0].uv[1],triangle.points[1].uv[1],triangle.points[2].uv[1]});
        if(east<=mask.west||west>=mask.east||south<=mask.north||north>=mask.south) {
            for(auto id:{a,b,c}) {
                auto& index=retained[id];
                if(index==missing) {
                    index=uint32_t(kept.vertices.size());
                    kept.vertices.push_back(mesh.vertices[id]);
                }
                kept.indices.push_back(index);
            }
            continue;
        }
        if(west>=mask.west&&east<=mask.east&&north>=mask.north&&south<=mask.south)continue;
        // Carve only the rectangular overlap from the current triangle. A
        // parent tile can remain visible right up to the ready patch boundary.
        appendPolygon(kept,clipUV(triangle,0,mask.west,false));
        appendPolygon(kept,clipUV(triangle,0,mask.east,true));
        const auto middle=clipUV(clipUV(triangle,0,mask.west,true),0,mask.east,false);
        appendPolygon(kept,clipUV(middle,1,mask.north,false));
        appendPolygon(kept,clipUV(middle,1,mask.south,true));
    }
    mesh=std::move(kept);
}

// Static DSM water and the moving sea occupy the same depth interval. Use
// the same local curved datum as the ocean shader. Keep mixed coastline
// triangles, the feathered outer chart and all unclassified catalogs.
void excludeFlattenedSea(EarthSurfaceBuilder& tile,const SurveySea& sea,double tolerance) {
    auto& mesh=tile.geometry;
    std::vector<bool> water(mesh.vertices.size());
    for(size_t i=0;i<mesh.vertices.size();++i) {
        water[i]=sea.contains(tile.chart,mesh.vertices[i].position,tolerance);
    }
    // A grid border has two top vertices and their two extruded copies.
    // Its skirt belongs to the same surface, including below mean sea level.
    if(tile.firstSkirtVertex) {
        for(size_t i=*tile.firstSkirtVertex;i+3<water.size();i+=4) {
            water[i+2]=water[i];
            water[i+3]=water[i+1];
        }
    }
    size_t kept=0;
    for(size_t i=0;i<mesh.indices.size();i+=3) {
        const auto a=mesh.indices[i],b=mesh.indices[i+1],c=mesh.indices[i+2];
        if(water[a]&&water[b]&&water[c])continue;
        mesh.indices[kept++]=a;mesh.indices[kept++]=b;mesh.indices[kept++]=c;
    }
    mesh.indices.resize(kept);
    if(!kept)mesh=NativeGeometryPage{};
}

void excludeChartSurface(EarthSurfaceBuilder& tile,const NativeEarthSettings::ChartSurface& mask,bool bridgeRasterBoundary) {
    const auto origin=mask.chart.toLocal(tile.chart.origin);
    const std::array sourceAxes{tile.chart.east,tile.chart.up,tile.chart.south};
    const std::array targetAxes{mask.chart.east,mask.chart.up,mask.chart.south};
    std::array<Vector,3> coefficients;
    for(size_t axis=0;axis<3;++axis)
        for(size_t i=0;i<3;++i)coefficients[axis][i]=dot(targetAxes[axis],sourceAxes[i]);
    struct Plane {size_t axis;double value;bool greater;};
    const Plane planes[]{{0,mask.minX,true},{0,mask.maxX,false},{2,mask.minZ,true},
        {2,mask.maxZ,false},{1,mask.minY,true}};
    const auto coordinate=[&](const NativeSurfaceVertex& vertex,size_t axis) {
        return origin[axis]+dot(coefficients[axis],asDouble(vertex.position));
    };
    const auto transition=bridgeRasterBoundary&&mask.edges?mask.transitionM:0.;
    const auto edgeCount=[&](size_t edge) {return (*mask.edges)[edge].size();};
    const auto edgeParameter=[&](size_t edge,double x,double z) {
        const auto fraction=edge<2?(z-mask.minZ)/(mask.maxZ-mask.minZ):(x-mask.minX)/(mask.maxX-mask.minX);
        return fraction*(edgeCount(edge)-1);
    };
    const auto localBoundarySample=[&](size_t edge,double sample)
            -> std::optional<NativeEarthSettings::ChartSurface::EdgeSample> {
        const auto& profile=(*mask.edges)[edge];
        if(profile.size()<2)return {};
        sample=std::clamp(sample,0.,double(profile.size()-1));
        const auto lo=std::min(size_t(sample),profile.size()-2);
        const auto& a=profile[lo];
        const auto& b=profile[lo+1];
        if(!std::isfinite(a.height)||!std::isfinite(b.height))return {};
        const auto t=float(sample-lo);
        return NativeEarthSettings::ChartSurface::EdgeSample{
            std::lerp(a.height,b.height,t),{std::lerp(a.normal[0],b.normal[0],t),
                std::lerp(a.normal[1],b.normal[1],t),std::lerp(a.normal[2],b.normal[2],t)}};
    };
    const auto terrainNormal=[&](const NativeVec3& normal) {
        return add(add(scale(coefficients[0],normal[0]),scale(coefficients[1],normal[1])),scale(coefficients[2],normal[2]));
    };
    const auto conformBoundary=[&](NativeGeometryPage& page) {
        if(transition<=0.)return;
        for(auto& vertex:page.vertices) {
            const auto x=coordinate(vertex,0),y=coordinate(vertex,1),z=coordinate(vertex,2);
            const std::array outward{mask.minX-x,x-mask.maxX,mask.minZ-z,z-mask.maxZ};
            const auto side=std::max_element(outward.begin(),outward.end());
            if(y<mask.minY||*side<-.02||*side>=transition)continue;
            const double distance=std::hypot(std::max({0.,outward[West],outward[East]}),
                std::max({0.,outward[North],outward[South]}));
            if(distance>=transition)continue;
            const auto edge=size_t(side-outward.begin());
            if(edgeCount(edge)<2)continue;
            const auto sample=localBoundarySample(edge,edgeParameter(edge,x,z));
            if(!sample)continue;
            const auto u=distance/transition;
            const auto weight=1.-u*u*(3.-2.*u);
            const auto difference=sample->height-y;
            vertex.position=asFloat(add(asDouble(vertex.position),scale(coefficients[1],difference*weight)));
            const auto normal=add(scale(asDouble(vertex.normal),1.-weight),scale(terrainNormal(sample->normal),weight));
            if(const auto size=length(normal);size>1.e-9)vertex.normal=asFloat(scale(normal,1./size));
        }
    };
    const auto sealBoundary=[&](NativeGeometryPage& page) {
        if(transition<=0.)return;
        const auto surfaceIndices=page.indices.size();
        std::array<std::set<std::pair<int64_t,int64_t>>,4> visited;
        // A coarse clipped segment may span multiple knots of the local
        // edge profile. Seal the remaining vertical slit at those knots
        // without extending the backdrop into the local XZ footprint.
        for(size_t i=0;i<surfaceIndices;i+=3)for(size_t side=0;side<3;++side) {
            auto a=page.vertices[page.indices[i+side]],b=page.vertices[page.indices[i+(side+1)%3]];
            for(size_t edge=0;edge<4;++edge) {
                if(edgeCount(edge)<2)continue;
                const auto& plane=planes[edge];
                constexpr double tolerance=.03;
                if(std::abs(coordinate(a,plane.axis)-plane.value)>tolerance||
                   std::abs(coordinate(b,plane.axis)-plane.value)>tolerance)continue;
                const auto parameter=[&](const auto& point) {
                    return edgeParameter(edge,coordinate(point,0),coordinate(point,2));
                };
                auto p0=parameter(a),p1=parameter(b);
                if(p1<p0) {std::swap(a,b);std::swap(p0,p1);}
                const auto first=std::max(p0,0.),last=std::min(p1,double(edgeCount(edge)-1));
                if(last-first<1.e-5||!visited[edge].emplace(std::llround(first*10000.),std::llround(last*10000.)).second)
                    continue;
                const auto knot=[&](double p) {
                    const auto t=float((p-p0)/(p1-p0));
                    NativeSurfaceVertex point;
                    for(size_t k=0;k<3;++k) {
                        point.position[k]=std::lerp(a.position[k],b.position[k],t);
                        point.normal[k]=std::lerp(a.normal[k],b.normal[k],t);
                    }
                    for(size_t k=0;k<2;++k)point.uv[k]=std::lerp(a.uv[k],b.uv[k],t);
                    auto cap=point;
                    const auto sample=localBoundarySample(edge,p);
                    if(sample)cap.position=asFloat(add(asDouble(point.position),
                        scale(coefficients[1],sample->height-coordinate(point,1))));
                    return std::tuple{point,cap,sample.has_value()};
                };
                auto [from,localFrom,validFrom]=knot(first);
                for(double p=std::min(last,std::floor(first)+1.);p<=last;) {
                    const auto [to,localTo,validTo]=knot(p);
                    if(validFrom&&validTo)appendPolygon(page,{{from,to,localTo,localFrom},4});
                    if(p==last)break;
                    from=to;
                    localFrom=localTo;
                    validFrom=validTo;
                    p=std::min(last,p+1.);
                }
            }
        }
    };
    auto& mesh=tile.geometry;
    if(mesh.vertices.empty())return;
    for(const auto& plane:planes) {
        const auto inside=[&](const auto& vertex,double margin) {
            const auto p=coordinate(vertex,plane.axis);
            return plane.greater?p>plane.value-margin:p<plane.value+margin;
        };
        if(std::none_of(mesh.vertices.begin(),mesh.vertices.end(),[&](const auto& vertex) {
            return inside(vertex,plane.axis==1?0.:transition);
        }))return;
    }

    NativeGeometryPage kept;
    kept.vertices.reserve(mesh.vertices.size());kept.indices.reserve(mesh.indices.size());
    std::vector<uint32_t> retained(mesh.vertices.size(),missing);
    const auto retain=[&](uint32_t id) {
        auto& index=retained[id];
        if(index==missing) {index=uint32_t(kept.vertices.size());kept.vertices.push_back(mesh.vertices[id]);}
        kept.indices.push_back(index);
    };
    const auto splitExtent=[&](const Polygon& part,size_t axis,double lo,double hi) {
        std::array<Polygon,3> strips{};
        if(!part.size)return strips;
        const auto project=[&](const auto& vertex){return coordinate(vertex,axis);};
        const auto end=part.points.begin()+part.size;
        if(std::all_of(part.points.begin(),end,[&](const auto& vertex){return project(vertex)<=lo;}))strips[0]=part;
        else if(std::all_of(part.points.begin(),end,[&](const auto& vertex){return project(vertex)>=hi;}))strips[2]=part;
        else {
            strips[0]=clipPlane(part,lo,false,project);
            strips[2]=clipPlane(part,hi,true,project);
            strips[1]=clipPlane(clipPlane(part,lo,true,project),hi,false,project);
        }
        return strips;
    };
    for(size_t i=0;i<mesh.indices.size();i+=3) {
        const auto a=mesh.indices[i],b=mesh.indices[i+1],c=mesh.indices[i+2];
        Polygon part{{mesh.vertices[a],mesh.vertices[b],mesh.vertices[c]},3};
        const bool entirelyOutside=std::any_of(std::begin(planes),std::end(planes),[&](const auto& plane) {
            const auto outside=[&](uint32_t index) {
                const auto p=coordinate(mesh.vertices[index],plane.axis);
                const auto margin=plane.axis==1?0.:transition;
                return plane.greater?p<=plane.value-margin:p>=plane.value+margin;
            };
            return outside(a)&&outside(b)&&outside(c);
        });
        if(entirelyOutside) {
            for(const auto id:{a,b,c})retain(id);
            continue;
        }
        if(transition>0.) {
            // Partition both sides within the entire morph collar, including
            // beyond the strict footprint's corners. Otherwise a vertical
            // plane can split the edge of one polygon only and the moved
            // intermediate vertex will no longer lie on its neighbour.
            const auto columns=splitExtent(part,0,mask.minX,mask.maxX);
            for(size_t x=0;x<columns.size();++x) {
                const auto rows=splitExtent(columns[x],2,mask.minZ,mask.maxZ);
                for(size_t z=0;z<rows.size();++z) {
                    if(x==1&&z==1)appendPolygon(kept,clipPlane(rows[z],mask.minY,false,
                        [&](const auto& vertex){return coordinate(vertex,1);}));
                    else appendPolygon(kept,rows[z]);
                }
            }
            continue;
        }
        // Split off the outside of each half-space and pass the remainder
        // onward. After the final plane only the occupied chart is removed.
        for(const auto& plane:planes) {
            const auto project=[&](const auto& vertex){return coordinate(vertex,plane.axis);};
            appendPolygon(kept,clipPlane(part,plane.value,!plane.greater,project));
            part=clipPlane(part,plane.value,plane.greater,project);
            if(!part.size)break;
        }
    }
    mesh=std::move(kept);
    conformBoundary(mesh);
    sealBoundary(mesh);
}

void excludeSurface(EarthSurfaceBuilder& mesh,const NativeEarthRegion& surface) {
    const auto& tile=mesh.region;
    const auto north=std::min(tile.north,surface.north),south=std::max(tile.south,surface.south);
    if(north<=south)return;
    const auto clip=[&](double west,double east) {
        west=std::max(west,tile.west);east=std::min(east,tile.east);
        if(west>=east)return;
        if(west==tile.west&&east==tile.east&&north==tile.north&&south==tile.south) {
            mesh.geometry={};
            return;
        }
        const auto longitude=tile.east-tile.west,latitude=tile.north-tile.south;
        excludeSurface(mesh.geometry,{float((west-tile.west)/longitude),float((east-tile.west)/longitude),
            float((tile.north-north)/latitude),float((tile.north-south)/latitude)});
    };
    if(surface.west<surface.east)clip(surface.west,surface.east);
    else {clip(surface.west,180.);clip(-180.,surface.east);}
}

uint64_t meshBytes(const NativeGeometryPage& mesh) {
    return uint64_t(mesh.vertices.capacity())*sizeof(NativeSurfaceVertex)+uint64_t(mesh.indices.capacity())*sizeof(uint32_t);
}

enum class EarthLod { Evaluate, Terminal, Refine };

struct Candidate {
    NativeEarthAddress address;
    std::shared_ptr<const NativeEarthTile> tile;
    std::array<double,2> heights;
    double error, priority, distance;
    EarthLod lod;
    bool charged=false, gpuPreferred=false;
};

struct ByProjectedError {
    bool operator()(const Candidate& left,const Candidate& right) const {
        return left.priority==right.priority?left.address>right.address:left.priority<right.priority;
    }
};

std::array<double,2> sampledSurfaceBounds(const NativeEarthTile& tile) {
    double low=std::numeric_limits<double>::infinity(),high=-low;
    for(const float height:tile.heights)if(std::isfinite(height)) {
        low=std::min(low,double(height));
        high=std::max(high,double(height));
    }
    if(low>high)return {-100000.,100000.};
    return {low,high};
}

std::optional<NativeEarthAddress> coarserNeighbor(NativeEarthAddress tile,
        const std::map<NativeEarthAddress,Candidate>& cover) {
    if(!tile.level)return {};
    const auto rows=1u<<tile.level,columns=2u*rows;
    const std::array adjacent{
        NativeEarthAddress{tile.level,(tile.x+columns-1)%columns,tile.y},
        NativeEarthAddress{tile.level,(tile.x+1)%columns,tile.y},
        NativeEarthAddress{tile.level,tile.x,tile.y?tile.y-1:rows},
        NativeEarthAddress{tile.level,tile.x,tile.y+1}};
    for(auto neighbor:adjacent) {
        if(neighbor.y>=rows)continue;
        while(neighbor.level) {
            neighbor=neighbor.parent();
            if(cover.contains(neighbor))return neighbor;
        }
    }
    return {};
}
}

NativeEarthAddress NativeEarthAddress::at(double latitude,double longitude,uint32_t level) {
    if(!std::isfinite(latitude)||std::abs(latitude)>90.||!std::isfinite(longitude)||level>addressLimit)
        throw std::invalid_argument("invalid native Earth coordinate or tile level");
    const auto rows=1u<<level;
    auto wrapped=std::remainder(longitude,360.);
    if(wrapped>=180.)wrapped-=360.;
    return {level,std::min(2u*rows-1,uint32_t((wrapped+180.)/180.*rows)),
        std::min(rows-1,uint32_t((90.-latitude)/180.*rows))};
}

NativeEarthAddress NativeEarthAddress::parent() const {
    return level?NativeEarthAddress{level-1,x/2,y/2}:*this;
}

NativeEarthVector nativeEarthEcef(double latitude,double longitude,double ellipsoidHeight) {
    if(!std::isfinite(latitude)||std::abs(latitude)>90.||!std::isfinite(longitude)||!std::isfinite(ellipsoidHeight))
        throw std::invalid_argument("invalid native Earth geodetic point");
    const auto normal=geodeticNormal(latitude,longitude);
    const auto radius=earthA/std::sqrt(1.-eccentricity2*normal[2]*normal[2]);
    return {(radius+ellipsoidHeight)*normal[0],(radius+ellipsoidHeight)*normal[1],
            (radius*(1.-eccentricity2)+ellipsoidHeight)*normal[2]};
}

NativeEarthChart nativeEarthChart(const std::array<double,4>& anchor) {
    const auto origin=nativeEarthEcef(anchor[0],anchor[1],anchor[2]);
    if(!std::isfinite(anchor[3]))throw std::invalid_argument("invalid native Earth heading");
    const auto longitude=radians(std::remainder(anchor[1],360.)),heading=radians(std::remainder(anchor[3],360.));
    const Vector east{-std::sin(longitude),std::cos(longitude),0.};
    const auto up=geodeticNormal(anchor[0],anchor[1]);
    const auto south=cross(east,up);
    return {origin,add(scale(east,std::cos(heading)),scale(south,std::sin(heading))),up,
            subtract(scale(south,std::cos(heading)),scale(east,std::sin(heading)))};
}

NativeEarthVector NativeEarthChart::toLocal(const NativeEarthVector& ecef) const {
    return rotateToLocal(*this,subtract(ecef,origin));
}

NativeEarthVector NativeEarthChart::toEcef(const NativeEarthVector& local) const {
    return add(origin,add(add(scale(east,local[0]),scale(up,local[1])),scale(south,local[2])));
}

struct NativeEarth::State {
    struct Cached {
        std::weak_ptr<const NativeEarthTile> input;
        std::array<std::weak_ptr<const NativeEarthTile>,4> neighbors;
        std::array<NativeEarthAddress,4> neighborAddresses;
        uint64_t revision, used;
        NativeEarthChart chart;
        std::optional<NativeEarthRegion> replacedSurface;
        std::vector<NativeEarthSettings::ChartSurface> localTerrain;
        std::optional<SurveySea> sea;
        std::shared_ptr<const NativeGeometryPage> mesh;
        bool allowColumns=false;
        std::shared_ptr<const NativeSolidInstance> columns;
        std::shared_ptr<const NativeEarthDemand::Grid> gridSource;
        std::shared_ptr<const NativeTexturePage> preview;
        uint64_t bytes() const {
            if(!columns)return (mesh?meshBytes(*mesh):0)+(preview?preview->rgba.size():0);
            return std::count_if(columns->pages.begin(),columns->pages.end(),[](const auto& page){return bool(page);})*
                sizeof(NativeSolidPage)+(gridSource?gridSource->elevations.size()*sizeof(float):0)+
                (columns->surfaceTexels?columns->surfaceTexels->size()*sizeof(uint32_t):0);
        }
    };
    const NativeEarthTileSource* source = nullptr;
    uint64_t generation = 0, frame = 0, bytes = 0;
    std::map<NativeEarthAddress,Cached> cache;
    std::weak_ptr<Group> group;
    std::vector<NativeEarthAddress> hotPages;
    std::vector<NativeEarthTileSource::PageHint> pageRequests;
    uint64_t lastSelection=0;
    std::array<double,4> anchor{};
    // A parked or newly replaced view must not pin a former working set.
    template<class F> void siblings(F visit) const {
        if(auto owner=group.lock())for(const auto& weak:owner->views) {
            auto peer=weak.lock();
            if(peer&&peer.get()!=this&&peer->source==source&&peer->generation==generation&&
               peer->anchor==anchor&&peer->group.lock()==owner&&owner->turn-peer->lastSelection<=owner->views.size())
                visit(*peer);
        }
    }

    // ECEF geometry is independent of the view. Retain both conservative
    // source bounds and the sampled surface bounds; never use the latter
    // to cull unknown children. No imagery ownership is kept by this table.
    struct TileMetrics {
        std::array<double,2> envelope{},surface{};
        Bounds conservative{},sampled{};
        std::weak_ptr<const NativeEarthTile> input;
        uint64_t revision=0;
        bool initialized=false;
    };
    std::map<NativeEarthAddress,TileMetrics> metrics;
    TileMetrics& metadata(NativeEarthAddress key) {
        if(metrics.size()>=8192)metrics.clear();
        auto [it,created]=metrics.try_emplace(key);
        if(created&&source&&source->immutableGeneration()) {
            siblings([&](const State& other){
                if(const auto cached=other.metrics.find(key);cached!=other.metrics.end())
                    it->second=cached->second;
            });
        }
        return it->second;
    }
    struct Selection {
        NativeMatrix clip;
        NativeVec3 eye;
        std::array<double,4> anchor;
        uint32_t maxLevel,limit;
        double pixelThreshold;
        bool operator==(const Selection&) const=default;
    };
    std::optional<Selection> stableSelection;
    std::map<NativeEarthAddress,Candidate> stableCover;
    std::set<NativeEarthAddress> refined;
    std::map<NativeEarthAddress,std::shared_ptr<const NativeEarthTile>> accepted;

    // Keep completed sibling reads while their peers are still in flight.
    // Older accepted tiles can bridge a return cut after source LRU eviction.
    struct Previous {
        std::shared_ptr<const NativeEarthTile> tile;
        uint64_t bytes,used;
    };
    std::map<NativeEarthAddress,Previous> history;
    uint64_t historyBytes=0;
    void remember(NativeEarthAddress key,const std::shared_ptr<const NativeEarthTile>& tile,uint64_t budget) {
        if(!budget)return;
        if(auto it=history.find(key);it!=history.end()) {it->second.used=frame;return;}
        uint64_t size=sizeof(NativeEarthTile)+tile->imagery.rgba.capacity()+
            tile->heights.capacity()*sizeof(float)+tile->columnOffsets.capacity()*sizeof(uint32_t)+
            tile->occupiedRuns.capacity()*sizeof(tile->occupiedRuns[0]);
        if(auto& c=tile->preparedCharts;c)size+=sizeof(*c)+sizeof(uint32_t)*
            (c->average.capacity()+(c->texels?c->texels->capacity():0));
        if(size>budget)return;
        history.emplace(key,Previous{tile,size,frame});
        historyBytes+=size;
    }
    void trimHistory(uint64_t budget) {
        std::erase_if(history,[&](const auto& pair){
            const auto& [key,page]=pair;
            if(!accepted.contains(key)&&frame-page.used<48&&budget)return false;
            historyBytes-=page.bytes;
            return true;
        });
        if(historyBytes<=budget)return;
        std::vector<decltype(history)::iterator> entries;
        for(auto it=history.begin();it!=history.end();++it)entries.push_back(it);
        std::sort(entries.begin(),entries.end(),[](auto a,auto b){
            return std::tie(a->second.used,a->first)<std::tie(b->second.used,b->first);
        });
        for(auto it:entries) {
            if(historyBytes<=budget)break;
            historyBytes-=it->second.bytes;
            history.erase(it);
        }
    }

    // A single predicted cover can survive an intervening zoom-out even
    // when the source's normal LRU evicts the destination. It never becomes
    // an accepted draw until the foreground selector visits it.
    decltype(accepted) forecastTiles;
    uint64_t forecastExpiry=0;
    std::deque<std::shared_ptr<NativeEarthDemand>> demand;
    std::optional<std::array<double,2>> previousUV;
    std::vector<NativeEarthDemand::TextureHint> retainedColors;

    void planDemand(NativeVoxelScene& scene,const NativeEarthView& view,const Vector& eye,
                    double pixels,uint32_t maxLevel,float pixelError) {
        scene.earthDemand.reset();
        if(!maxLevel)return;
        const double lon=std::atan2(eye[1],eye[0]),horizontal=std::hypot(eye[0],eye[1]);
        const double lat=std::atan2(eye[2],horizontal*(1.-eccentricity2));
        const double height=horizontal*std::cos(lat)+eye[2]*std::sin(lat)-
            earthA*std::sqrt(1.-eccentricity2*std::sin(lat)*std::sin(lat));
        const auto& m=view.viewProjection;
        const auto heading=radians(scene.anchor[3]);
        const double x=m[3],z=m[11],len=std::max(.0001,std::hypot(x,z));
        auto next=std::make_shared<NativeEarthDemand>();
        next->parameters={{float(1.+lon/std::numbers::pi),float(.5-lat/std::numbers::pi),
                          float(std::cos(lat)),float(std::abs(height))},
                         {float((x*std::cos(heading)-z*std::sin(heading))/len),
                          float((x*std::sin(heading)+z*std::cos(heading))/len),float(pixels),pixelError},
                         {maxLevel,NativeEarthDemand::side,0,0}};
        const std::array uv{1.+lon/std::numbers::pi,.5-lat/std::numbers::pi};
        if(previousUV) {
            const double dx=std::remainder(uv[0]-(*previousUV)[0],2.);
            const double dy=uv[1]-(*previousUV)[1];
            // A teleport discards prediction. Never use extrapolated
            // coordinates for the current view's culling or error test.
            if(std::hypot(dx*std::cos(lat),dy)<.003)
                next->input.motion={float(dx),float(dy),0,0};
        }
        previousUV=uv;
        const auto window=source->streamingWindow();
        next->retainedColors=std::move(retainedColors);
        next->anchor=scene.anchor;
        next->clip=view.viewProjection;
        next->localEye=view.eye;
        const auto chart=nativeEarthChart(scene.anchor);
        const auto planes=frustumPlanes(view.viewProjection,chart);
        for(size_t i=0;i<planes.size();++i) {
            const auto& plane=planes[i];
            const auto scale=length(plane.normal);
            if(scale<1.e-12)continue;
            auto& dst=next->input.planes[i];
            for(size_t j=0;j<3;++j)dst[j]=float(plane.normal[j]/scale);
            dst[3]=float((plane.distance-dot(plane.normal,chart.origin))/scale);
        }
        next->input.eye={float(eye[0]),float(eye[1]),float(eye[2]),window.maximumAbsHeightM};
        next->parameters.budget[1]=1;
        next->parameters.budget[3]=source->usesDefaultLodError()?(window.includesSeaLevel?2u:1u):0u;
        // Reserve room for foreground coverage and transition pages. The
        // shader ranks both present and missing pages against this quota.
        next->parameters.budget[0]=window.residentCapacity-window.residentCapacity/4;
        if(window.detail) {
            const auto& r=*window.detail;
            next->parameters.detail={float(1.+r.west/180.),float(.5-r.north/180.),
                                     float(1.+r.east/180.),float(.5-r.south/180.)};
            next->parameters.limits[2]=window.fallbackMaxLevel;
            next->parameters.limits[3]=1;
        }
        for(const auto& key:window.unavailable)next->exclude(key.level,key.x,key.y);
        for(const auto& [key,tile]:accepted)next->exclude(key.level,key.x,key.y);
        if(demand.size()>=4)demand.pop_front();
        demand.push_back(next);
        scene.earthDemand=std::move(next);
    }

    void stream(NativeEarthTileSource& catalog,NativeEarthStats& stats,uint32_t limit) {
        for(size_t i=demand.size();i>0;--i) {
            auto pages=std::atomic_load(&demand[i-1]->ready);
            if(!pages)continue;
            const auto mailbox=demand[i-1];
            demand.erase(demand.begin(),demand.begin()+i);
            if(const auto feedback=std::atomic_load(&mailbox->feedback)) {
                std::vector<NativeEarthAddress> hot;
                const auto& center=mailbox->parameters.centre;
                const auto levels=std::min(limit,mailbox->parameters.limits[0]);
                for(uint32_t word=0;word<levels*8;++word) {
                    const uint32_t level=1+word/8;
                    const int n=1<<level;
                    for(auto bits=feedback->retained[word];bits;bits&=bits-1) {
                        int slot=int(word%8)*32+std::countr_zero(bits);
                        int x=int(center[0]*n)+slot%16-8,y=int(center[1]*n)+slot/16-8;
                        if(y>=0&&y<n)hot.push_back({level,uint32_t(x)&uint32_t(2*n-1),uint32_t(y)});
                    }
                }
                hotPages=hot;
                siblings([&](const State& other){
                    hot.insert(hot.end(),other.hotPages.begin(),other.hotPages.end());
                });
                if(hot.size()>hotPages.size()) {
                    view_runtime::uniquePages(hot);
                    stats.sharedWorkingSet=uint32_t(hot.size()-hotPages.size());
                }
                catalog.retainWorkingSet(hot);
                for(auto key:hot) {
                    if(key.level<12)continue;
                    auto page=cache.find(key);
                    if(page!=cache.end()&&page->second.columns&&page->second.columns->surfaceTexels)
                        retainedColors.emplace_back(page->second.columns->surfaceTexels);
                }
                stats.gpuRetained=uint32_t(hot.size());
            }
            // The GPU reduces the whole hierarchy to a bounded, sorted
            // request batch. Recheck I/O races without scanning the catalog.
            std::array<NativeEarthTileSource::PageHint,NativeEarthDemand::batch> hints;
            size_t count=0;
            for(const auto& p:*pages) {
                if(!p[3])break;
                if(!p[0]||p[0]>limit||p[1]>=(2u<<p[0])||p[2]>=(1u<<p[0]))continue;
                const NativeEarthAddress address{p[0],p[1],p[2]};
                if(!catalog.mayRefine(address.parent())||!catalog.contains(address))continue;
                ++stats.gpuCandidates;
                if(!accepted.contains(address))hints[count++]={address,double(p[3])};
            }
            pageRequests.assign(hints.begin(),hints.begin()+count);
            auto merged=pageRequests;
            siblings([&](const State& other) {
                stats.mergedRequests+=uint32_t(view_runtime::mergeRequests(merged,other.pageRequests));
            });
            if(merged.size()!=count||stats.mergedRequests)view_runtime::prioritize(merged);
            stats.gpuRequests+=catalog.prefetchBatch(merged,12);
            break;
        }
    }
    void reset(const NativeEarthTileSource& newSource) {
        hotPages.clear();pageRequests.clear();
        source=&newSource;
        generation=newSource.generation();
        stableSelection.reset();stableCover.clear();history.clear();historyBytes=0;
        previousUV.reset();retainedColors.clear();demand.clear();metrics.clear();cache.clear();refined.clear();accepted.clear();forecastTiles.clear();bytes=0;
    }

    void trim(uint64_t maxBytes) {
        while(bytes>maxBytes&&!cache.empty()) {
            const auto first=std::min_element(cache.begin(),cache.end(),[](const auto& a,const auto& b) {
                return a.second.used<b.second.used;
            });
            bytes-=first->second.bytes();
            cache.erase(first);
        }
    }
};

NativeEarth::NativeEarth():state_(std::make_shared<State>()) {}
void NativeEarth::setGroup(const std::shared_ptr<Group>& owner) {
    if(state_->group.lock()==owner)return;
    if(auto old=state_->group.lock())
        std::erase_if(old->views,[&](const auto& item){return item.expired()||item.lock()==state_;});
    state_->group=owner;
    state_->hotPages.clear();state_->pageRequests.clear();
    if(owner) {
        std::erase_if(owner->views,[](const auto& item){return item.expired();});
        owner->views.emplace_back(state_);
    }
}
NativeEarth::~NativeEarth()=default;

NativeEarthStats NativeEarth::append(NativeVoxelScene& scene,NativeEarthTileSource& source,
                                    const NativeEarthView& view,const NativeEarthSettings& settings) {
    return select(scene,source,view,settings,false);
}

NativeEarthStats NativeEarth::appendWhenReady(NativeVoxelScene& scene,NativeEarthTileSource& source,
                                             const NativeEarthView& view,const NativeEarthSettings& settings) {
    return select(scene,source,view,settings,false,true);
}

NativeEarthStats NativeEarth::prefetch(const NativeVoxelScene& current,NativeEarthTileSource& source,
                                      const NativeEarthView& view,const NativeEarthSettings& settings) {
    NativeVoxelScene forecast;
    forecast.anchor=current.anchor;
    return select(forecast,source,view,settings,true);
}

NativeEarthStats NativeEarth::select(NativeVoxelScene& scene,NativeEarthTileSource& source,
                                    const NativeEarthView& view,const NativeEarthSettings& settings,bool forecast,bool defer) {
    if(!finite(view.viewProjection)||!finite(view.eye)||!view.heightPixels||
       !(view.verticalFovRadians>0.f&&view.verticalFovRadians<3.14f)||settings.maxVisibleTiles<2||
       settings.maxVisibleTiles>1024||!(std::isfinite(settings.pixelError)&&settings.pixelError>0.f))
        throw std::invalid_argument("invalid native Earth view or tile budget");
    if(const auto& r=settings.replacedSurface;r&&
       !(r->north>r->south&&r->north<=90.&&r->south>=-90.&&std::abs(r->west)<=180.&&
         std::abs(r->east)<=180.&&r->west!=r->east))
        throw std::invalid_argument("invalid loaded terrain replacement bounds");
    auto& state=*state_;
    if(state.source!=&source||state.generation!=source.generation())state.reset(source);
    if(state.anchor!=scene.anchor){state.hotPages.clear();state.pageRequests.clear();}
    state.anchor=scene.anchor;
    if(auto owner=state.group.lock())state.lastSelection=++owner->turn;
    if(settings.voxelColumns)source.enableColumnPreparation();
    source.beginSelection();
    if(!forecast) {
        if(!defer)++state.frame;
        if(state.frame>state.forecastExpiry)state.forecastTiles.clear();
    }
    const auto chart=nativeEarthChart(scene.anchor);
    const auto eye=chart.toEcef(asDouble(view.eye));
    const auto planes=frustumPlanes(view.viewProjection,chart);
    const auto pixels=.5*view.heightPixels/std::tan(.5*view.verticalFovRadians);
    const auto maxLevel=std::min({source.maxLevel(),settings.maxLevel,addressLimit});

    NativeEarthStats stats;
    std::shared_ptr<NativeEarthDemand> classified;
    std::shared_ptr<const NativeEarthDemand::Output> classification;
    bool moved=false,canUseLod=false;
    if(!forecast)for(auto it=state.demand.rbegin();it!=state.demand.rend();++it) {
        const auto& request=**it;
        if(request.anchor!=scene.anchor||!(classification=std::atomic_load(&request.feedback)))continue;
        moved=request.clip!=view.viewProjection||request.localEye!=view.eye;
        if(moved) {
            // Never extrapolate the horizon mask. The swept frustum allows
            // 128 m and .04 normal displacement, with headroom for ECEF floats.
            const auto previous=asDouble(request.localEye);
            if(length(subtract(previous,asDouble(view.eye)))>120.)continue;
            const auto old=frustumPlanes(request.clip,chart);
            const auto offset=subtract(chart.toEcef(previous),chart.origin);
            bool compatible=true;
            for(size_t j=0;j<planes.size();++j) {
                const double a=length(old[j].normal),b=length(planes[j].normal);
                if(a<1.e-12&&b<1.e-12)continue;
                if(a<1.e-12||b<1.e-12){compatible=false;break;}
                const auto delta=subtract(scale(planes[j].normal,1./b),scale(old[j].normal,1./a));
                if(length(delta)>.039||std::abs(dot(delta,offset)+
                    planes[j].distance/b-old[j].distance/a)>120.){compatible=false;break;}
            }
            if(!compatible)continue;
        }
        classified=*it;
        const auto ratio=pixels*request.parameters.screen[3]/(settings.pixelError*request.parameters.screen[2]);
        canUseLod=ratio>=.999&&ratio<=1.001;
        break;
    }
    const State::Selection selection{view.viewProjection,view.eye,scene.anchor,maxLevel,
                                     settings.maxVisibleTiles,pixels/settings.pixelError};
    stats.reusedCover=!forecast&&state.stableSelection==selection;
    const bool immutable=source.immutableGeneration();
    const uint64_t historyBudget=immutable?std::min<uint64_t>(settings.meshCacheBytes/8,32ull<<20):0;
    std::vector<NativeEarthAddress> retainedReads;
    const auto historical=[&](NativeEarthAddress address)->std::shared_ptr<const NativeEarthTile>{
        if(!historyBudget)return {};
        if(auto prev=state.accepted.find(address);prev!=state.accepted.end())return prev->second;
        if(auto prev=state.history.find(address);prev!=state.history.end()) {
            ++stats.historyHits;
            prev->second.used=state.frame;
            return prev->second.tile;
        }
        return {};
    };
    std::map<NativeEarthAddress,Candidate> working;
    auto& cover=stats.reusedCover?state.stableCover:working;
    std::priority_queue<Candidate,std::vector<Candidate>,ByProjectedError> candidates;
    std::map<NativeEarthAddress,std::vector<Candidate>> deferred;
    std::set<NativeEarthAddress> refined;
    decltype(state.accepted) accepted;
    struct VisibleTile {NativeEarthRegion region;double worldError,error;EarthLod lod=EarthLod::Evaluate;};
    using Decision=NativeEarthDemand;
    const bool defaultLod=canUseLod&&source.usesDefaultLodError()&&classified->parameters.budget[3];
    const auto visible=[&](NativeEarthAddress address,uint32_t code=0u) -> std::optional<VisibleTile> {
        if(Decision::rejected(code,moved)) {
            ++stats.gpuCulled;
            return {};
        }
        const auto region=nativeEarthRegion(address);
        // For a certified branch the GPU owns both the visibility and LOD
        // decision. No host ECEF construction, horizon or distance test.
        if(defaultLod&&(code&3u)==Decision::Visible) {
            const bool split=(code&Decision::Split);
            if(split||address.level==maxLevel||(code&Decision::Stop)) {
                ++stats.gpuResolved;
                return VisibleTile{region,earthA*radians(region.east-region.west)/32.,0.,
                    split&&address.level<maxLevel?EarthLod::Refine:EarthLod::Terminal};
            }
        }
        auto& meta=state.metadata(address);
        const auto range=heightBounds(source,address);
        if(!meta.initialized||meta.envelope!=range) {
            meta.conservative=tileBounds(region,range);
            meta.envelope=range;
            meta.initialized=true;
        }
        const auto& bounds=meta.conservative;
        if(classified&&classified->marked(classification->interior,address.level,address.x,address.y))
            ++stats.gpuInterior;
        else if(outsideFrustum(bounds,chart,planes)){++stats.frustumCulled;return {};}
        if(behindHorizon(bounds,eye)){++stats.horizonCulled;return {};}
        const auto error=source.geometricError(address);
        const double estimate=earthA*radians(region.east-region.west)/32.;
        const auto worldError=error&&std::isfinite(*error)&&*error>=0.?*error:estimate;
        // A certified decision replaces the CPU error test. Ranking and
        // I/O still use the sampled surface error for visible descendants.
        if(canUseLod&&!error&&address.level<maxLevel) {
            if((code&Decision::Split))
                return VisibleTile{region,worldError,0.,EarthLod::Refine};
            if((code&Decision::Stop))
                return VisibleTile{region,worldError,0.,EarthLod::Terminal};
        }
        return VisibleTile{region,worldError,worldError*pixels/distanceTo(bounds,eye)};
    };
    // The conservative height envelope protects unknown descendants from
    // being culled. Use the visible surface footprint when spending the page
    // budget so off-screen tiles do not outrank terrain near ground cameras.
    const auto priority=[&](const VisibleTile& area,const Bounds& bounds) {
        const double weight=outsideFrustum(bounds,chart,planes)?.05:1.;
        return weight*area.worldError*pixels/distanceTo(bounds,eye);
    };
    const auto candidate=[&](NativeEarthAddress address,const VisibleTile& area,std::shared_ptr<const NativeEarthTile> tile) {
        auto& meta=state.metadata(address);
        if(!tile->revision||meta.revision!=tile->revision||meta.input.lock()!=tile) {
            meta.surface=sampledSurfaceBounds(*tile);
            meta.sampled=tileBounds(area.region,meta.surface);
            meta.revision=tile->revision;
            meta.input=tile;
        }
        const auto stable=state.refined.contains(address)?1.18:1.;
        const double distance=distanceTo(meta.sampled,eye);
        const double rank=area.lod==EarthLod::Terminal||address.level>=maxLevel?0.:
            stable*((outsideFrustum(meta.sampled,chart,planes)?.05:1.)*area.worldError*pixels/distance);
        return Candidate{address,std::move(tile),meta.surface,area.error,rank,distance,area.lod};
    };
    const auto insert=[&](Candidate tile) {
        accepted.emplace(tile.address,tile.tile);
        cover.emplace(tile.address,tile);
        const auto a=tile.address;
        if(a.level>=maxLevel||!source.mayRefine(a))return;
        if(tile.lod==EarthLod::Terminal){++stats.gpuLodStops;return;}
        if(tile.lod==EarthLod::Refine)++stats.gpuLodSplits;
        candidates.push(std::move(tile));
    };
    const auto lookup=[&](NativeEarthAddress address,std::shared_ptr<const NativeEarthTile> resident) {
        if(resident)return resident;
        // Hold the last accepted hierarchy across a source LRU eviction.
        // Keeping its ancestors also gives a continuous cover on zoom-out.
        const auto previous=state.accepted.find(address);
        if(previous!=state.accepted.end())return previous->second;
        if(auto staged=state.forecastTiles.find(address);staged!=state.forecastTiles.end()) {
            ++stats.forecastHits;
            return staged->second;
        }
        return std::shared_ptr<const NativeEarthTile>{};
    };
    if(!stats.reusedCover)for(uint32_t x=0;x<2;++x) {
        const NativeEarthAddress address{0,x,0};
        if(!source.contains(address))continue;
        const auto area=visible(address);
        if(!area)continue;
        if(auto tile=lookup(address,source.resident(address)))insert(candidate(address,*area,std::move(tile)));
        else {source.request(address,area->error);++stats.requests;}
    }
    // Budget changes to the selected hierarchy, never root coverage.
    // The previous cut is free even if its geometry cache was trimmed.
    // An already accepted sibling group can therefore stay visible while
    // subsequent frames spend their budget on deeper children.
    const auto activationLimit=(!defer&&!forecast&&!state.accepted.empty())?settings.activationBudget:0u;
    bool balancePass=true;
    while(!candidates.empty()||!deferred.empty()) {
        if(candidates.empty()) {
            // At sparse catalog edges a neighbour may have no visible
            // children or only inherited coverage. Its neighbours can
            // still refine using the existing coarse-edge stitching.
            // Try them once after exhausting the balanced selection.
            balancePass=false;
            for(auto& [neighbor,waiting]:deferred) {
                (void)neighbor;
                stats.seamFallbacks+=uint32_t(waiting.size());
                for(auto& tile:waiting)candidates.push(std::move(tile));
            }
            deferred.clear();
        }
        auto coarse=candidates.top();candidates.pop();
        const auto threshold=settings.pixelError*(state.refined.contains(coarse.address)?.8:1.);
        if(coarse.lod==EarthLod::Evaluate&&coarse.error<=threshold)continue;
        // Keep adjacent visible pages at a level difference of at most one.
        // Revisit an otherwise eligible refinement once its neighbor splits.
        if(const auto neighbor=balancePass?coarserNeighbor(coarse.address,cover):std::nullopt) {
            deferred[*neighbor].push_back(std::move(coarse));
            continue;
        }

        const auto childrenKeys=children(coarse.address);
        const auto packed=classified?classified->childrenOf(*classification,coarse.address.level,
            coarse.address.x,coarse.address.y):0u;
        std::array<std::optional<VisibleTile>,4> areas;
        uint32_t included=0;
        const auto branch=defaultLod?Decision::branch(*classification,coarse.address.level,
            coarse.address.x,coarse.address.y,packed,moved):0u;
        if(branch) {
            included=branch&15u;
            ++stats.gpuBranches;
            ++stats.gpuGroups;
            stats.gpuResolved+=std::popcount(included);
            stats.gpuCulled+=4u-std::popcount(included);
            for(uint32_t mask=included;mask;mask&=mask-1u) {
                const auto i=std::countr_zero(mask);
                const auto region=nativeEarthRegion(childrenKeys[i]);
                const bool split=(branch&(16u<<i))&&childrenKeys[i].level<maxLevel;
                areas[i]=VisibleTile{region,earthA*radians(region.east-region.west)/32.,0.,
                    split?EarthLod::Refine:EarthLod::Terminal};
            }
        } else {
            const auto decided=stats.gpuCulled+stats.gpuResolved;
            for(unsigned i=0;i<4;++i) {
                const auto address=childrenKeys[i];
                const uint32_t code=packed?(packed>>(4*i))&15u:
                    classified?classified->decision(*classification,address.level,address.x,address.y):0u;
                areas[i]=visible(address,code);
                if(areas[i])included|=1u<<i;
            }
            if(stats.gpuCulled+stats.gpuResolved==decided+4u)++stats.gpuGroups;
        }
        if(!included)continue;
        if(cover.size()-1+std::popcount(included)>settings.maxVisibleTiles){++stats.budgetFallbacks;continue;}
        uint32_t present=included;
        for(unsigned i=0;i<4;++i)if((included&(1u<<i))&&!source.contains(childrenKeys[i]))present&=~(1u<<i);
        NativeEarthTileSource::Siblings resident{};
        uint32_t fetch=present;
        if(immutable)for(unsigned i=0;i<4;++i)if(present&(1u<<i)) {
            resident[i]=historical(childrenKeys[i]);
            if(resident[i]) {
                fetch&=~(1u<<i);
                retainedReads.push_back(childrenKeys[i]);
            }
        }
        if(fetch) {
            auto loaded=source.residentGroup(childrenKeys,fetch);
            for(unsigned i=0;i<4;++i)if(fetch&(1u<<i))resident[i]=std::move(loaded[i]);
        } else if(present)++stats.retainedSiblingGroups;
        std::array<Candidate,4> group;
        unsigned count=0;
        bool fullyResident=present==included;
        for(unsigned i=0;i<4;++i)if(present&(1u<<i)) {
            const auto address=childrenKeys[i];
            const auto& area=*areas[i];
            if(auto tile=lookup(address,std::move(resident[i])))group[count++]=candidate(address,area,std::move(tile));
            else {source.request(address,priority(area,tileBounds(area.region,coarse.heights)));++stats.requests;fullyResident=false;}
        }
        std::span fine(group.data(),count);
        if(!fullyResident) {
            if(!forecast)for(const auto& tile:fine)state.remember(tile.address,tile.tile,historyBudget);
            ++stats.residentFallbacks;
            continue;
        }
        if(activationLimit) {
            uint32_t cost=0,preferred=0;
            for(auto& child:fine) {
                const auto& a=child.address;
                if(state.accepted.contains(a))continue;
                child.charged=true;
                child.gpuPreferred=classified&&classified->marked(classification->retained,a.level,a.x,a.y);
                ++cost;
                preferred+=child.gpuPreferred;
            }
            // A small reserve for GPU-ranked tiles helps the foreground
            // survive a burst of peripheral requests. Always allow one
            // complete group even if a caller chose a one-tile limit.
            const uint32_t limit=preferred?activationLimit:activationLimit-activationLimit/8;
            // Replacing a parent removes that leaf from this frame's bill.
            // Only the final cover needs geometry or texture uploads.
            const auto carried=stats.activatedTiles-uint32_t(coarse.charged);
            if(cost>uint32_t(coarse.charged)&&stats.activatedTiles&&carried+cost>limit) {
                ++stats.deferredSplits;
                continue;
            }
            stats.activatedTiles=carried+cost;
            stats.gpuPriorityTiles=stats.gpuPriorityTiles-uint32_t(coarse.gpuPreferred)+preferred;
        }
        cover.erase(coarse.address);
        for(auto& tile:fine)insert(std::move(tile));
        if(auto waiting=deferred.find(coarse.address);waiting!=deferred.end()) {
            for(auto& tile:waiting->second)candidates.push(std::move(tile));
            deferred.erase(waiting);
        }
        refined.insert(coarse.address);
    }
    // Foreground jobs always outrank prefetch on the streaming source.
    // Consume fenced feedback during interactive parent fallback as well.
    if(!forecast&&(!stats.requests||(!defer&&source.usesDefaultLodError())))state.stream(source,stats,maxLevel);
    if(!retainedReads.empty())source.touchRetained(retainedReads);
    source.endSelection();
    if(forecast) {
        // Limit speculative ownership even when a catalog has very large
        // orthophotos. Under pressure the normal parent fallback still works.
        auto remaining=std::min<uint64_t>(settings.meshCacheBytes/2,64ull<<20);
        state.forecastTiles.clear();
        for(auto& [address,tile]:accepted) {
            const uint64_t bytes=tile->imagery.rgba.size()+tile->heights.size()*sizeof(float)+
                tile->columnOffsets.size()*sizeof(uint32_t)+tile->occupiedRuns.size()*sizeof(tile->occupiedRuns[0]);
            if(bytes>remaining)continue;
            remaining-=bytes;
            state.forecastTiles.emplace(address,std::move(tile));
        }
        state.forecastExpiry=state.frame+32;
        return stats;
    }

    if(defer) {
        if(stats.requests) {
            state.accepted.insert(accepted.begin(),accepted.end());
            state.trimHistory(historyBudget);
            return stats;
        }
        ++state.frame;
    }
    state.planDemand(scene,view,eye,pixels,maxLevel,settings.pixelError);
    scene.localOceanCoverage=1.f;
    if(scene.ocean) {
        // Once the dominant waves are subpixel, use the regional survey as
        // the distant water colour. Check residency before fading the chart.
        const bool surveyed=std::any_of(cover.begin(),cover.end(),[&](const auto& page) {
            return page.second.tile->flattenedSeaToleranceM>0&&page.first==
                NativeEarthAddress::at(scene.anchor[0],scene.anchor[1],page.first.level);
        });
        if(surveyed) {
            const auto& water=*scene.ocean;
            const auto largest=std::max_element(water.waves.begin(),water.waves.end(),
                [](const auto& a,const auto& b){return std::abs(a.amplitudeM)<std::abs(b.amplitudeM);});
            const auto wavelength=largest!=water.waves.end()&&largest->waveNumber>0.f?
                2.*std::numbers::pi/largest->waveNumber:20.;
            const auto footprint=std::max(0.,double(view.eye[1])-water.meanHeightM)/pixels;
            const auto ratio=footprint/std::clamp(wavelength,8.,80.);
            const auto t=std::clamp((ratio-.20)/.80,0.,1.);
            scene.localOceanCoverage=float(1.-t*t*(3.-2.*t));
        }
    }
    struct Build {
        NativeEarthAddress address;
        std::shared_ptr<const NativeEarthTile> input;
        NeighborTiles neighbors;
        std::array<NativeEarthAddress,4> neighborAddresses;
        std::optional<SurveySea> sea;
        bool allowColumns;
        State::Cached output{};
        bool directSea=false;
    };
    std::vector<Build> jobs;
    // Allocate the display working set nearest first. Reserve both the
    // ordinary brick slots and colour payload before launching workers.
    std::set<NativeEarthAddress> columnSet;
    if(settings.voxelColumns&&!settings.replacedSurface&&settings.localTerrain.empty()) {
        struct RankedPage {double distance;NativeEarthAddress address;uint64_t bytes;};
        std::vector<RankedPage> ranked;
        for(const auto& [address,selected]:cover) {
            const auto& tile=*selected.tile;
            const uint32_t border=tile.layout==NativeEarthHeightLayout::GridVertices?1:0;
            if(address.level<12||tile.width<=border||tile.height<=border||
               tile.width>64+border||tile.height>64+border)continue;
            const auto nx=tile.width-border,nz=tile.height-border;
            if(tile.imagery.width>8*nx||tile.imagery.height>8*nz)continue;
            const auto levels=border?1u:detail::earthVolumeLayout(tile).levels;
            if(!levels)continue;
            // Conservative even if the vertical range contains empty bricks.
            auto bytes=((nx+7)/8)*((nz+7)/8)*((levels+7)/8)*sizeof(NativeSolidPage);
            if(!tile.imagery.rgba.empty())bytes+=size_t(nx)*nz*256;
            ranked.push_back({selected.distance,address,bytes});
        }
        std::stable_sort(ranked.begin(),ranked.end(),[](const auto& a,const auto& b){return a.distance<b.distance;});
        uint64_t left=std::min(settings.meshCacheBytes,settings.columnBudgetBytes);
        for(const auto& [distance,address,bytes]:ranked) {
            if(bytes>left)continue;
            left-=bytes;
            columnSet.insert(address);
        }
    }
    for(const auto& [address,selected]:cover) {
        const auto& tile=*selected.tile;
        NeighborTiles neighbors;
        if(tile.layout==NativeEarthHeightLayout::GridVertices) {
            const auto columns=2u<<address.level,rows=1u<<address.level;
            const auto find=[&](uint32_t x,uint32_t y)->NeighborTile {
                NativeEarthAddress neighbor{address.level,x,y};
                while(true) {
                    if(const auto candidate=cover.find(neighbor);candidate!=cover.end()) {
                        const auto& adjacent=candidate->second.tile;
                        if(adjacent->layout==tile.layout)return {neighbor,adjacent};
                        break;
                    }
                    if(!neighbor.level)break;
                    neighbor=neighbor.parent();
                }
                return {};
            };
            neighbors={find((address.x+columns-1)%columns,address.y),find((address.x+1)%columns,address.y),
                address.y?find(address.x,address.y-1):NeighborTile{},
                address.y+1<rows?find(address.x,address.y+1):NeighborTile{}};
        }
        const std::array neighborAddresses{neighbors[0].address,neighbors[1].address,neighbors[2].address,neighbors[3].address};
        std::optional<SurveySea> sea;
        if(tile.flattenedSeaToleranceM>0&&scene.ocean&&scene.localOceanCoverage==1.f) {
            const auto& ocean=*scene.ocean;
            const auto heading=radians(scene.anchor[3]);
            sea=SurveySea{chart,.66*ocean.halfExtentM,ocean.meanHeightM,ocean.inverseEastRadius,
                ocean.inverseNorthRadius,std::sin(heading),std::cos(heading),ocean.meanSlope};
        }
        const bool allowColumns=columnSet.contains(address);
        const auto findReady=[&](const State& other)->const State::Cached* {
            const auto cached=other.cache.find(address);
            if(cached!=other.cache.end()&&cached->second.allowColumns==allowColumns&&cached->second.replacedSurface==settings.replacedSurface&&
           cached->second.localTerrain==settings.localTerrain&&cached->second.sea==sea&&
           cached->second.neighborAddresses==neighborAddresses&&
           std::equal(cached->second.neighbors.begin(),cached->second.neighbors.end(),neighbors.begin(),
               [](const auto& a,const auto& b){return !a.owner_before(b.tile)&&!b.tile.owner_before(a);})&&
           ((tile.revision&&cached->second.revision==tile.revision)||cached->second.input.lock()==selected.tile))return &cached->second;
            return nullptr;
        };
        if(findReady(state)) {
            ++stats.reusedMeshes;
        } else {
            const State::Cached* shared=nullptr;
            state.siblings([&](const State& other){if(!shared)shared=findReady(other);});
            if(shared) {
                auto& dst=state.cache[address];
                state.bytes-=dst.bytes();
                dst=*shared;
                state.bytes+=dst.bytes();
                ++stats.sharedMeshes;
                ++stats.reusedMeshes;
                continue;
            }
            jobs.push_back({address,selected.tile,neighbors,neighborAddresses,sea,allowColumns});
        }
    }
    const auto buildStart=std::chrono::steady_clock::now();
    // Workers read immutable neighbour snapshots and publish in address order
    // only after the entire batch has joined, including on worker failure.
    const bool progressive=std::any_of(scene.orthoCovers.begin(),scene.orthoCovers.end(),
        [](const auto& item){return item.index!=UINT32_MAX;});
    VoxelTaskScheduler::shared().parallelFor(VoxelTaskScheduler::Kind::Terrain,jobs.size(),
        [&](size_t begin,size_t end) {
            for(size_t i=begin;i<end;++i) {
                auto& [address,input,neighbors,neighborAddresses,sea,allowColumns,output,directSea]=jobs[i];
                const auto& tile=*input;
                EarthSurfaceBuilder mesh(address,tile,neighbors,sea,allowColumns);
                directSea=mesh.directSea;
                if(sea&&!directSea)excludeFlattenedSea(mesh,*sea,tile.flattenedSeaToleranceM);
                if(settings.replacedSurface)excludeSurface(mesh,*settings.replacedSurface);
                for(const auto& surface:settings.localTerrain)
                    excludeChartSurface(mesh,surface,tile.layout==NativeEarthHeightLayout::GridVertices);
                mesh.geometry.sphere=nativePageSphere(mesh.geometry);
                output={input,{neighbors[0].tile,neighbors[1].tile,neighbors[2].tile,neighbors[3].tile},
                    neighborAddresses,tile.revision,state.frame,mesh.chart,settings.replacedSurface,
                    settings.localTerrain,sea,mesh.columns?nullptr:std::make_shared<const NativeGeometryPage>(std::move(mesh.geometry)),
                    allowColumns,std::move(mesh.columns),std::move(mesh.gridSource),{}};
                // Cold globe tiles compete with local orthophotos on a cut.
                // Build a small, UV-compatible preview on the terrain worker.
                const auto& src=tile.imagery;
                if(!output.columns&&!settings.localTerrain.empty()&&src.width>=64&&src.height>=64&&
                   src.encoding==NativeTextureEncoding::Srgb&&src.rgba.size()==size_t(src.width)*src.height*4) {
                    constexpr unsigned side=32;
                    NativeTexturePage small{side,side,std::vector<uint8_t>(side*side*4)};
                    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x) {
                        unsigned sum[4]{};
                        for(unsigned j=1;j<=3;j+=2)for(unsigned k=1;k<=3;k+=2) {
                            const auto col=(4*x+k)*src.width/(4*side),row=(4*y+j)*src.height/(4*side);
                            for(unsigned c=0;c<4;++c)sum[c]+=src.rgba[(row*src.width+col)*4+c];
                        }
                        for(unsigned c=0;c<4;++c)small.rgba[(y*side+x)*4+c]=uint8_t((sum[c]+2)/4);
                    }
                    output.preview=publishNativeTexturePage(std::move(small));
                }
            }
        });
    if(!jobs.empty())stats.geometryBuildMs=std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-buildStart).count();
    for(auto& job:jobs) {
        stats.directSeaTiles+=job.directSea;
        auto& dst=state.cache[job.address];
        state.bytes-=dst.bytes();
        state.bytes+=job.output.bytes();
        dst=std::move(job.output);
    }
    for(const auto& [address,selected]:cover) {
        const auto& tile=*selected.tile;
        auto& entry=state.cache.at(address);
        entry.used=state.frame;
        if(entry.columns) {
            auto& solid=scene.solids.emplace_back(*entry.columns);
            if(tile.preparedCharts&&solid.surfaceTexels==tile.preparedCharts->texels)++stats.preparedChartTiles;
            solid.object=drawName(address);
            if(entry.gridSource&&scene.earthDemand)
                scene.earthDemand->grids.emplace(solid.surfaceTexels.get(),entry.gridSource);
            solid.pose=detail::placeColumns(poseInChart(entry.chart,chart),solid.pose);
            stats.columnPages+=uint32_t(std::count_if(solid.pages.begin(),solid.pages.end(),
                [](const auto& page){return bool(page);}));
            stats.columnBytes+=entry.bytes();
            ++stats.columnTiles;
            ++stats.tiles;
            continue;
        }
        if(entry.mesh->indices.empty())continue;
        if(scene.geometry.size()>=missing||scene.textures.size()>=missing)
            throw std::length_error("native Earth scene exceeds page addressing range");
        NativeSurfaceDraw draw;
        draw.object=drawName(address);
        draw.terrain=true;
        draw.geometry=uint32_t(scene.geometry.size());
        draw.pose=poseInChart(entry.chart,chart);
        draw.surface={1.f,.86f,0.f,0.f};
        if(!tile.imagery.rgba.empty()) {
            draw.texture=uint32_t(scene.textures.size());
            scene.textures.emplace_back(selected.tile,&tile.imagery);
            if(progressive&&entry.preview)scene.orthoCovers.push_back({draw.texture,entry.preview});
        } else draw.tint={.36f,.38f,.39f,1.f};
        scene.geometry.push_back(entry.mesh);
        scene.draws.push_back(std::move(draw));
        ++stats.tiles;
        stats.triangles+=entry.mesh->indices.size()/3;
    }
    if(!stats.reusedCover) {
        // Wait for refinement hysteresis to settle before caching a cut.
        // Keep running GPU feedback and page publication on paused views.
        if(source.immutableGeneration()&&!stats.requests&&!stats.residentFallbacks&&!stats.deferredSplits&&refined==state.refined) {
            state.stableCover=std::move(working);
            state.stableSelection=selection;
        } else {
            state.stableSelection.reset();
            state.stableCover.clear();
        }
        state.refined=std::move(refined);
        if(historyBudget)for(const auto& [key,tile]:state.accepted)
            if(!accepted.contains(key))state.remember(key,tile,historyBudget);
        state.accepted=std::move(accepted);
    }
    state.trimHistory(historyBudget);
    stats.historyBytes=state.historyBytes;
    state.trim(settings.meshCacheBytes-state.historyBytes);
    return stats;
}

}
