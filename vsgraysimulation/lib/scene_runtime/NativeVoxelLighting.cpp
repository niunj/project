#include <vsgraysim/engine/ComputedResources.h>
#include <vsgraysim/asset_runtime/PageVersion.h>
#include <bit>
#include <vsgraysim/render/VoxelTaskScheduler.h>
#include <vsgraysim/render/NativeVoxelLighting.h>

#include <vsgraysim/scene_runtime/NativeContentKey.h>
#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <chrono>
#include <future>
#include <map>
#include <unordered_map>
#include <numbers>
#include <optional>
#include <tuple>
#include <utility>

namespace vsgraysim::render {
namespace {

using Vec3=NativeVec3;
using Vec4=NativeDrawLighting::Lobe;
constexpr std::array probeSpacing{2.5f,8.f};
constexpr float viewReach=150.f, radianceReach=55.f, shadowReach=95.f, secondaryReach=22.f;
constexpr float rayEpsilon=.035f;
constexpr size_t maxProbes=192, maxCachedProbes=384, probesPerUpdate=18;
constexpr unsigned probeRays=48;
// A CPU triangle BVH is only a fallback for the screen lighting path.  Large
// streamed terrain/asset pages must not be allowed to rebuild that BVH on the
// render thread: a single high-resolution page can otherwise turn one frame
// into hundreds of milliseconds.  The page remains resident and is rendered
// normally; its direct/indirect lighting comes from the GPU path until a
// suitable CPU lighting representation is available.
constexpr size_t maxCpuLightingTriangles=250'000;
constexpr float pi=std::numbers::pi_v<float>;
constexpr std::array<Vec3,6> axes{{
    {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}
}};

Vec3 add(Vec3 a,const Vec3& b) {
    for(size_t i=0;i<3;++i)a[i]+=b[i];
    return a;
}
Vec3 subtract(Vec3 a,const Vec3& b) {
    for(size_t i=0;i<3;++i)a[i]-=b[i];
    return a;
}
Vec3 scale(Vec3 a,float b) {
    for(auto& v:a)v*=b;
    return a;
}
Vec3 multiply(Vec3 a,const Vec3& b) {
    for(size_t i=0;i<3;++i)a[i]*=b[i];
    return a;
}
float dot(const Vec3& a,const Vec3& b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
Vec3 cross(const Vec3& a,const Vec3& b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
Vec3 unit(const Vec3& v) {
    const float squared=dot(v,v);
    return squared>1.e-15f&&std::isfinite(squared)?scale(v,1.f/std::sqrt(squared)):Vec3{};
}
Vec3 rgb(const Vec4& rgba) {return {rgba[0],rgba[1],rgba[2]};}
bool finite(const Vec3& v) {
    return std::all_of(v.begin(),v.end(),[](float x) {return std::isfinite(x);});
}

struct Bounds {
    static constexpr float infinity=std::numeric_limits<float>::infinity();
    Vec3 low{infinity,infinity,infinity},high{-infinity,-infinity,-infinity};
    bool valid() const {
        return finite(low)&&finite(high)&&low[0]<=high[0]&&low[1]<=high[1]&&low[2]<=high[2];
    }
    void include(const Vec3& point) {
        for(size_t i=0;i<3;++i) {
            low[i]=std::min(low[i],point[i]);
            high[i]=std::max(high[i],point[i]);
        }
    }
    void include(const Bounds& other) {
        if(other.valid()) {include(other.low);include(other.high);}
    }
    Vec3 center() const {return add(scale(low,.5f),scale(high,.5f));}
};

Vec3 closest(const Bounds& box,Vec3 point) {
    for(size_t i=0;i<3;++i)point[i]=std::clamp(point[i],box.low[i],box.high[i]);
    return point;
}
float distanceSquared(const Bounds& box,const Vec3& point) {
    const auto delta=subtract(point,closest(box,point));
    return dot(delta,delta);
}
bool overlap(const Bounds& a,const Bounds& b) {
    for(size_t i=0;i<3;++i)if(a.low[i]>b.high[i]||a.high[i]<b.low[i])return false;
    return true;
}
Bounds neighborhood(const Vec3& point,float distance) {
    const Vec3 extent{distance,distance,distance};
    return {subtract(point,extent),add(point,extent)};
}

struct Ray {Vec3 origin,direction;};

bool hitsBounds(const Ray& ray,const Bounds& bounds,float reach) {
    float first=0.f,last=reach;
    for(size_t axis=0;axis<3;++axis) {
        const float o=ray.origin[axis],d=ray.direction[axis];
        if(std::abs(d)<1.e-10f) {
            if(o<bounds.low[axis]||o>bounds.high[axis])return false;
            continue;
        }
        const float a=(bounds.low[axis]-o)/d,b=(bounds.high[axis]-o)/d;
        first=std::max(first,std::min(a,b));
        last=std::min(last,std::max(a,b));
        if(first>last)return false;
    }
    return true;
}

class Bvh {
    struct Entry {Bounds bounds;Vec3 center;uint32_t index;};
    struct Node {Bounds bounds;uint32_t first,last,left=0,right=0;};
public:
    void build(std::span<const Bounds> bounds) {
        entries_.clear();nodes_.clear();entries_.reserve(bounds.size());
        for(uint32_t i=0;i<bounds.size();++i) {
            if(bounds[i].valid())entries_.push_back({bounds[i],bounds[i].center(),i});
        }
        nodes_.reserve(entries_.size()/2+1);
        if(!entries_.empty())split(0,static_cast<uint32_t>(entries_.size()));
    }
    void refit(std::span<const Bounds> bounds) {
        for(auto node=nodes_.rbegin();node!=nodes_.rend();++node) {
            node->bounds={};
            if(node->left) {
                node->bounds.include(nodes_[node->left].bounds);
                node->bounds.include(nodes_[node->right].bounds);
            } else {
                for(uint32_t i=node->first;i<node->last;++i)node->bounds.include(bounds[entries_[i].index]);
            }
        }
    }
    template<class Visitor>
    bool visit(const Ray& ray,float& reach,Visitor&& visitor) const {
        return !nodes_.empty()&&traverse(0,ray,reach,visitor);
    }
private:
    uint32_t split(uint32_t first,uint32_t last) {
        const uint32_t node=static_cast<uint32_t>(nodes_.size());
        Bounds enclosing,centers;
        for(uint32_t i=first;i<last;++i) {
            enclosing.include(entries_[i].bounds);
            centers.include(entries_[i].center);
        }
        nodes_.push_back({enclosing,first,last});
        if(last-first>8) {
            const auto extent=subtract(centers.high,centers.low);
            const size_t axis=static_cast<size_t>(std::max_element(extent.begin(),extent.end())-extent.begin());
            // Spatial midpoint is a single partition over the page. Only
            // badly skewed distributions need a median selection. Bound the
            // recursion even when all primitive centroids are identical.
            const float pivot=centers.low[axis]+extent[axis]*.5f;
            const auto begin=entries_.begin()+first,end=entries_.begin()+last;
            uint32_t middle=first+(last-first)/2;
            if(extent[axis]>0.f) {
                const auto splitAt=std::partition(begin,end,[axis,pivot](const Entry& e){return e.center[axis]<pivot;});
                const auto margin=(last-first+7)/8;
                if(splitAt-begin>=margin&&end-splitAt>=margin)
                    middle=static_cast<uint32_t>(splitAt-entries_.begin());
                else std::nth_element(begin,entries_.begin()+middle,end,[axis](const Entry& a,const Entry& b) {
                    return a.center[axis]==b.center[axis]?a.index<b.index:a.center[axis]<b.center[axis];
                });
            }
            const uint32_t left=split(first,middle),right=split(middle,last);
            nodes_[node].left=left;nodes_[node].right=right;
        }
        return node;
    }
    template<class Visitor>
    bool traverse(uint32_t index,const Ray& ray,float& reach,Visitor& visitor) const {
        const auto& node=nodes_[index];
        if(!hitsBounds(ray,node.bounds,reach))return false;
        if(node.left)return traverse(node.left,ray,reach,visitor)||traverse(node.right,ray,reach,visitor);
        for(uint32_t i=node.first;i<node.last;++i)if(visitor(entries_[i].index))return true;
        return false;
    }
    std::vector<Entry> entries_;
    std::vector<Node> nodes_;
};

struct Affine {
    std::array<Vec3,3> world, inverse;
    Vec3 translation;
    Vec3 worldPoint(const Vec3& p) const {
        return add(translation,add(scale(world[0],p[0]),add(scale(world[1],p[1]),scale(world[2],p[2]))));
    }
    Vec3 localVector(const Vec3& v) const {
        return {dot(inverse[0],v),dot(inverse[1],v),dot(inverse[2],v)};
    }
    Vec3 worldNormal(const Vec3& n) const {
        return unit(add(scale(inverse[0],n[0]),add(scale(inverse[1],n[1]),scale(inverse[2],n[2]))));
    }
};

std::optional<Affine> transform(const NativeMatrix& mat) {
    Affine affine{};
    affine.world={Vec3{mat[0],mat[1],mat[2]},Vec3{mat[4],mat[5],mat[6]},Vec3{mat[8],mat[9],mat[10]}};
    affine.translation={mat[12],mat[13],mat[14]};
    const Vec3 a=cross(affine.world[1],affine.world[2]);
    const float determinant=dot(affine.world[0],a);
    if(!std::isfinite(determinant)||std::abs(determinant)<1.e-12f)return std::nullopt;
    affine.inverse={scale(a,1.f/determinant),scale(cross(affine.world[2],affine.world[0]),1.f/determinant),
                    scale(cross(affine.world[0],affine.world[1]),1.f/determinant)};
    return affine;
}

Bounds worldBounds(const Bounds& local,const Affine& affine) {
    Bounds world;
    if(local.valid())for(unsigned i=0;i<8;++i) {
        world.include(affine.worldPoint({i&1?local.high[0]:local.low[0],
                                        i&2?local.high[1]:local.low[1],i&4?local.high[2]:local.low[2]}));
    }
    return world;
}

uint64_t appendHash(uint64_t hash,std::span<const std::byte> bytes) {
    hash=(hash^bytes.size())*1099511628211ull;
    while(bytes.size()>=sizeof(uint64_t)) {
        uint64_t word;
        std::memcpy(&word,bytes.data(),sizeof(word));
        hash=(hash^word)*1099511628211ull;
        hash^=hash>>29;
        bytes=bytes.subspan(sizeof(word));
    }
    for(auto byte:bytes)hash=(hash^std::to_integer<uint8_t>(byte))*1099511628211ull;
    return hash;
}
template<class T> uint64_t appendHash(uint64_t hash,const T& value) {
    return appendHash(hash,std::as_bytes(std::span(&value,1)));
}
constexpr uint64_t hashBasis=14695981039346656037ull;
struct GeometryKey {
    uint64_t vertices,indices;
    size_t vertexCount,indexCount;
    auto operator<=>(const GeometryKey&) const = default;
};
GeometryKey geometryKey(const NativeGeometryPage& page) {
    return {appendHash(hashBasis,std::as_bytes(std::span(page.vertices))),
        appendHash(hashBasis,std::as_bytes(std::span(page.indices))),page.vertices.size(),page.indices.size()};
}

struct Mesh {
    explicit Mesh(std::shared_ptr<const NativeGeometryPage> source):page(std::move(source)) {
        const auto& vertices=page->vertices;
        const auto& indices=page->indices;
        std::vector<Bounds> triangles(indices.size()/3);
        for(size_t i=0;i<triangles.size();++i) {
            const size_t t=i*3;
            for(size_t corner=0;corner<3;++corner)triangles[i].include(vertices[indices[t+corner]].position);
        }
        bvh.build(triangles);
    }
    std::shared_ptr<const NativeGeometryPage> page;
    Bvh bvh;
};

struct Page {
    Bounds localBounds;
    std::shared_ptr<const Mesh> mesh;
    bool used=false, cpuLightingDeferred=false;
    uint64_t lastUse=0,seen=0;
    // Last transform for this immutable page. Recompute on any pose change,
    // including multiple instances referencing one page in the same frame.
    NativeMatrix pose{};
    std::optional<Affine> affine;
    Bounds world;
};

struct Instance {
    std::string object;
    GeometryKey geometry;
    NativeMatrix pose;
    uint64_t material;
    Bounds world;
    Affine transform;
    std::shared_ptr<const Mesh> mesh;
    uint32_t draw;
};

struct Hit {
    uint32_t draw=UINT32_MAX;
    Vec3 position{},normal{};
    std::array<float,2> uv{};
};

// Direction is intentionally not renormalized after transforming the ray to
// the instance chart. Its parameter remains a world-space distance.
std::optional<std::array<float,3>> hitTriangle(const Ray& local,const Vec3& a,const Vec3& b,const Vec3& c,float reach) {
    const auto e0=subtract(b,a),e1=subtract(c,a);
    const auto h=cross(local.direction,e1);
    const float determinant=dot(e0,h);
    if(std::abs(determinant)<1.e-10f)return std::nullopt;
    const float inverse=1.f/determinant;
    const auto offset=subtract(local.origin,a);
    const float u=dot(offset,h)*inverse;
    if(u<0.f||u>1.f)return std::nullopt;
    const auto q=cross(offset,e0);
    const float v=dot(local.direction,q)*inverse;
    if(v<0.f||u+v>1.f)return std::nullopt;
    const float t=dot(e1,q)*inverse;
    if(t<=.0001f||t>=reach)return std::nullopt;
    return std::array<float,3>{t,u,v};
}

float srgbToLinear(float x) {
    return x<=.04045f?x/12.92f:std::pow((x+.055f)/1.055f,2.4f);
}

Vec4 texel(const NativeTexturePage& texture,uint32_t x,uint32_t y) {
    const auto* data=texture.rgba.data()+4*(size_t(y)*texture.width+x);
    if(texture.encoding==NativeTextureEncoding::Rgb9e5) {
        const uint32_t packed=uint32_t(data[0])|(uint32_t(data[1])<<8)|(uint32_t(data[2])<<16)|(uint32_t(data[3])<<24);
        const float exponent=std::ldexp(1.f,int(packed>>27)-24);
        return {float(packed&511u)*exponent,float((packed>>9)&511u)*exponent,
            float((packed>>18)&511u)*exponent,1.f};
    }
    Vec4 result{data[0]/255.f,data[1]/255.f,data[2]/255.f,data[3]/255.f};
    if(texture.encoding==NativeTextureEncoding::Srgb)for(size_t c=0;c<3;++c)result[c]=srgbToLinear(result[c]);
    return result;
}

Vec4 sample(const NativeVoxelScene& scene,uint32_t index,std::array<float,2> uv,Vec4 fallback) {
    if(index>=scene.textures.size())return fallback;
    const auto& texture=*scene.textures[index];
    const float x=std::clamp(std::clamp(uv[0],0.f,1.f)*texture.width-.5f,0.f,float(texture.width-1));
    const float y=std::clamp(std::clamp(uv[1],0.f,1.f)*texture.height-.5f,0.f,float(texture.height-1));
    const auto x0=static_cast<uint32_t>(x),y0=static_cast<uint32_t>(y);
    const auto x1=std::min(x0+1,texture.width-1),y1=std::min(y0+1,texture.height-1);
    const auto a=texel(texture,x0,y0),b=texel(texture,x1,y0),c=texel(texture,x0,y1),d=texel(texture,x1,y1);
    Vec4 result{};
    for(size_t i=0;i<4;++i)result[i]=std::lerp(std::lerp(a[i],b[i],x-x0),std::lerp(c[i],d[i],x-x0),y-y0);
    return result;
}

Vec3 fresnel(const Vec3& f0,float cosine) {
    const float grazing=std::pow(1.f-std::clamp(cosine,0.f,1.f),5.f);
    Vec3 value;
    for(size_t i=0;i<3;++i)value[i]=std::lerp(f0[i],1.f,grazing);
    return value;
}

// Unit incident radiance responses. Keep linear coefficients in the cache
// until interpolation. Only the draw upload needs compact coefficients.
using Transport = std::array<std::array<Vec3,4>,6>;
uint32_t encodeTransfer(Vec3 v) {
    uint32_t packed=0;
    for(unsigned c=0;c<3;++c) {
        auto q=uint32_t(std::sqrt(std::clamp(v[c]*.25f,0.f,1.f))*1023.f+.5f);
        packed|=q<<(10*c);
    }
    return packed;
}

Vec3 surfaceLobe(const Vec3& f0,const Vec3& normal,const Vec3& outgoing,const Vec3& sun,
                 Vec3& ambient,float roughness,bool visible) {
    const float nv=std::max(.01f,dot(normal,outgoing));
    const auto reflection=subtract(scale(normal,2.f*nv),outgoing);
    ambient=scale(fresnel(f0,nv),.25f+.75f*std::clamp(.5f+.5f*reflection[1],0.f,1.f));
    if(!visible)return {};

    // A prefiltered probe represents a cone. Widen the analytic sun lobe
    // for nearly mirrored hits so isolated samples do not create fireflies.
    const float rough=std::max(roughness,.24f),alpha2=rough*rough*rough*rough;
    const float nl=std::max(.0001f,dot(normal,sun));
    const auto half=unit(add(outgoing,sun));
    const float nh=std::max(0.f,dot(normal,half));
    const float denominator=nh*nh*(alpha2-1.f)+1.f;
    const float distribution=alpha2/(pi*denominator*denominator);
    const auto mask=[alpha2](float cosine) {
        return 2.f*cosine/(cosine+std::sqrt(alpha2+(1.f-alpha2)*cosine*cosine));
    };
    const float weight=distribution*mask(nv)*mask(nl)/(4.f*nv);
    return scale(fresnel(f0,dot(outgoing,half)),weight);
}

struct ProbeKey {
    std::array<int64_t,3> cell{};
    uint32_t tier=0;
    auto operator<=>(const ProbeKey&) const = default;
};
struct WeightedProbe {ProbeKey key;float weight;};
using ProbeCorners=std::array<WeightedProbe,8>;
struct Probe {
    NativeDrawLighting lighting;
    Transport response{};
    uint64_t touched=0,computed=0;
    bool valid=false,refresh=true,insideSurface=false;
};

Vec3 probePosition(const ProbeKey& key) {
    const auto step=probeSpacing[key.tier];
    return {float(key.cell[0])*step,float(key.cell[1])*step,float(key.cell[2])*step};
}

ProbeCorners corners(const Vec3& point,uint32_t tier,float densityWeight) {
    std::array<int64_t,3> first{};
    Vec3 fraction{};
    for(size_t axis=0;axis<3;++axis) {
        const float grid=point[axis]/probeSpacing[tier];
        const float base=std::floor(grid);
        first[axis]=static_cast<int64_t>(base);
        fraction[axis]=grid-base;
    }
    ProbeCorners result{};
    for(unsigned i=0;i<result.size();++i) {
        auto& corner=result[i];
        corner.weight=densityWeight;
        corner.key.tier=tier;
        for(unsigned axis=0;axis<3;++axis) {
            const bool upper=(i&(1u<<axis))!=0;
            corner.key.cell[axis]=first[axis]+int(upper);
            corner.weight*=upper?fraction[axis]:1.f-fraction[axis];
        }
    }
    return result;
}

struct MaterialSample {Vec3 diffuse,f0,emission;float ao,roughness;};

// Match native_voxel_surface.glsl. The fourth material slot is a
// non-radiometric detail atlas for turf and fine terrain, even at night.
// Use the effective slot in both the probe cache key and ray evaluation.
uint32_t emissionPage(const NativeSurfaceDraw& draw) {
    if(draw.detail==NativeSurfaceDraw::Detail::Wood&&draw.woodyProfile[1]==3.f)return UINT32_MAX;
    return draw.vegetationUv||(draw.terrain&&(draw.groundMaterialDetail==5u||draw.groundMaterialDetail==7u||draw.groundMaterialDetail==9u))?UINT32_MAX:draw.emissiveTexture;
}

MaterialSample lightMaterial(const NativeVoxelScene& scene,const Hit& hit) {
    const auto& draw=scene.draws[hit.draw];
    const auto albedo=multiply(rgb(draw.tint),rgb(sample(scene,draw.texture,hit.uv,{1,1,1,1})));
    const auto packed=sample(scene,draw.surfaceTexture,hit.uv,{1,1,1,1});
    const float metal=std::clamp(packed[2]*draw.surface[2],0.f,1.f);
    MaterialSample material{};
    material.ao=std::clamp(packed[0]*draw.surface[0],0.f,1.f);
    material.roughness=std::clamp(packed[1]*draw.surface[1],.04f,1.f);
    material.emission=rgb(sample(scene,emissionPage(draw),hit.uv,{0,0,0,1}));
    for(size_t channel=0;channel<3;++channel) {
        const auto base=std::clamp(albedo[channel],0.f,1.f);
        material.f0[channel]=std::lerp(.04f,base,metal);
        material.diffuse[channel]=base*(1.f-metal)*(1.f-material.f0[channel]);
    }
    return material;
}

Vec3 cosineDirection(const Vec3& normal,float radial,float angle) {
    const auto tangent=unit(cross(std::abs(normal[1])<.95f?Vec3{0,1,0}:Vec3{1,0,0},normal));
    const auto bitangent=cross(normal,tangent);
    const float disk=std::sqrt(radial);
    return add(scale(normal,std::sqrt(1.f-radial)),
        add(scale(tangent,disk*std::cos(angle)),scale(bitangent,disk*std::sin(angle))));
}

float fract(float value) {return value-std::floor(value);}

}

// The geometry BVHs, page keys and worker are common. Probe validity and
// the receiver tree refer to the previous camera-local surface selection.
namespace {
// Two tiers, eight fixed corner directions per exact receiver. A hit bit
// represents only line-of-sight, never accumulated radiance or probe age.
struct ReceiverVisibility {
    Vec3 origin{};
    uint32_t known=0,blocked=0;
};

struct LightingViewState {
    std::vector<ReceiverVisibility> links;
    std::map<GeometryKey,Page> pages;
    std::vector<Instance> instances;
    Bvh sceneBvh;
    std::map<ProbeKey,Probe> probes;
    std::vector<NativeDrawLighting> output;
    NativeVoxelLightingStats stats;
    std::array<double,4> anchor{};
    Vec3 sun{};
    std::vector<NativeVoxelPointLight> lamps;
    double previousTime=0.;
    bool hasPrevious=false;

};
}
struct NativeVoxelLighting::Impl : LightingViewState {
    struct Change {Bounds bounds;bool invalidate;};

    using BuildInputs=std::map<GeometryKey,std::shared_ptr<const NativeGeometryPage>>;
    using BuiltMeshes=std::map<GeometryKey,std::shared_ptr<const Mesh>>;
    // At most one immutable batch per renderer. Never capture a draw, a
    // camera, the mutable scene or a pointer to the cache on the worker.
    std::future<BuiltMeshes> building;
    struct PublishedGeometry {
        std::weak_ptr<const NativeGeometryPage> owner;
        GeometryKey key;
        Bounds bounds;
    };
    std::unordered_map<const NativeGeometryPage*,PublishedGeometry> geometryKeys;
    std::unordered_map<const NativeTexturePage*,std::pair<std::weak_ptr<const NativeTexturePage>,uint64_t>> textureKeys;
    uint64_t frame=0; // shared mesh cache age
    uint64_t selected=0;
    std::map<uint64_t,LightingViewState> parked;

    std::vector<std::pair<uint32_t,uint32_t>> reliefLinks;
    std::vector<Change> prepare(const NativeVoxelScene&,const Vec3& eye,bool screenRelief);
    Hit trace(const NativeVoxelScene&,const Ray&,float reach,bool shadow=false) const;
    Probe integrate(const NativeVoxelScene&,const ProbeKey&) const;
    Vec3 directDiffuse(const NativeVoxelScene&,const Hit&,const MaterialSample&,Vec3& solar,bool& sunVisible) const;
};

std::vector<NativeVoxelLighting::Impl::Change> NativeVoxelLighting::Impl::prepare(const NativeVoxelScene& scene,const Vec3& eye,bool screenRelief) {
    if(building.valid()&&building.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        for(auto& [key,mesh]:building.get()) {
            // The other camera may have submitted while the worker ran.
            // Publish once, only to views still referencing that exact page.
            auto publish=[&](LightingViewState& view) {
                auto it=view.pages.find(key);
                if(it==view.pages.end()||!it->second.used)return false;
                it->second.mesh=mesh;
                return true;
            };
            bool used=publish(*this);
            for(auto& [_,view]:parked)used|=publish(view);
            if(used)++stats.builtGeometry;
        }
    }
    BuildInputs batch;
    size_t inlineBudget=4096,batchBudget=maxCpuLightingTriangles;
    // Retain the version-indexed directory across successive submissions.
    // Age unseen entries below, after every instance has had a chance to use them.
    std::erase_if(geometryKeys,[](const auto& entry){return entry.second.owner.expired();});
    std::erase_if(textureKeys,[](const auto& entry){return entry.second.first.expired();});
    std::vector<Instance> nextInstances;
    std::vector<Bounds> bounds;
    nextInstances.reserve(scene.draws.size());bounds.reserve(scene.draws.size());
    // Relief is appended after its parent. Share only with a receiver actually
    // admitted this frame, never with an absent/damaged or differently posed shell.
    reliefLinks.clear();
    struct Receiver {uint32_t index=UINT32_MAX;Bounds box;};
    std::unordered_map<std::string_view,Receiver> hosts;
    if(screenRelief)for(const auto& draw:scene.draws)
        if(draw.detail==NativeSurfaceDraw::Detail::FacadeRelief)hosts.try_emplace(draw.object);
    const float sceneReach=viewReach+radianceReach+secondaryReach+shadowReach+2.f*probeSpacing.back();
    for(uint32_t i=0;i<scene.draws.size();++i) {
        const auto& draw=scene.draws[i];
        // These pages hold a shader template. Their stored vertices do not
        // describe the foliage positions seen by a CPU lighting ray.
        if(draw.vegetationUv)continue;
        if(!hosts.empty()&&draw.detail==NativeSurfaceDraw::Detail::FacadeRelief) {
            const auto host=hosts.at(draw.object).index;
            if(host!=UINT32_MAX&&scene.draws[host].pose==draw.pose) {
                reliefLinks.emplace_back(i,host);
                continue;
            }
        }
        if(draw.geometry>=scene.geometry.size())continue;
        const auto& resource=scene.geometry[draw.geometry];
        const auto& geometry=*resource;
        const auto [identity,unseen]=geometryKeys.try_emplace(resource.get());
        if(unseen)identity->second={resource,geometryKey(geometry)};
        const auto& key=identity->second.key;
        const auto [entry,inserted]=pages.try_emplace(key);
        auto& page=entry->second;
        if(inserted) {
            if(identity->second.bounds.valid())page.localBounds=identity->second.bounds;
            else for(const auto& vertex:geometry.vertices)page.localBounds.include(vertex.position);
        }
        if(page.seen!=frame){page.used=false;page.seen=frame;}
        if(!page.affine||page.pose!=draw.pose) {
            page.pose=draw.pose;
            page.affine=transform(draw.pose);
            if(!page.affine)continue;
            page.world=worldBounds(page.localBounds,*page.affine);
        }
        const auto& affine=page.affine;
        const auto& world=page.world;
        if(!world.valid()||distanceSquared(world,eye)>sceneReach*sceneReach)continue;
        // Casements are unit assets placed in each opening, not meshes
        // in the shell's coordinates. Share the admitted shell's far-field
        // probes only within the reveal. Their live shading stays per pixel.
        if(screenRelief&&draw.detail==NativeSurfaceDraw::Detail::FacadeRelief&&draw.groundMaterialDetail>=6&&draw.groundMaterialDetail<=9) {
            const auto& host=hosts.at(draw.object);
            if(host.index!=UINT32_MAX&&distanceSquared(host.box,world.low)<=.24f*.24f&&
               distanceSquared(host.box,world.high)<=.24f*.24f) {
                reliefLinks.emplace_back(i,host.index);
                continue;
            }
        }
        if(!page.mesh) {
            for(const auto& [_,view]:parked) {
                const auto it=view.pages.find(key);
                if(it!=view.pages.end()&&it->second.mesh) {
                    page.mesh=it->second.mesh;
                    break;
                }
            }
        }
        if(!page.mesh) {
            const size_t triangles=geometry.indices.size()/3;
            if(page.cpuLightingDeferred||triangles>maxCpuLightingTriangles) {
                // Keep the page in the cache so every frame does not retry a
                // known-expensive BVH build.  This does not affect collision,
                // voxel queries or the Vulkan draw; it only selects the
                // existing GPU lighting fallback for this page.
                page.cpuLightingDeferred=true;
                page.used=true;
                ++stats.deferredGeometry;
                stats.deferredTriangles=std::max(stats.deferredTriangles,
                    static_cast<uint32_t>(std::min<size_t>(triangles,std::numeric_limits<uint32_t>::max())));
                continue;
            }
            if(triangles>inlineBudget) {
                if(!page.used) {
                    ++stats.pendingGeometry;
                    if(!building.valid()&&triangles<=batchBudget) {
                        batch.emplace(key,resource);
                        batchBudget-=triangles;
                    }
                }
                page.used=true;
                continue;
            }
            inlineBudget-=triangles;
            page.mesh=std::make_shared<Mesh>(resource);++stats.builtGeometry;
        }
        page.used=true;
        uint64_t material=appendHash(appendHash(appendHash(hashBasis,draw.tint),draw.surface),uint32_t(draw.transparent));
        for(auto index:{draw.texture,draw.surfaceTexture,emissionPage(draw)}) {
            if(index>=scene.textures.size()) {material=appendHash(material,UINT32_MAX);continue;}
            const auto& texture=scene.textures[index];
            const auto [identity,unseen]=textureKeys.try_emplace(texture.get());
            if(unseen) {
                const auto key=detail::textureKey(texture);
                identity->second={texture,appendHash(key.digest,key.second)};
            }
            material=appendHash(material,identity->second.second);
        }
        if(!hosts.empty()&&!draw.terrain&&!draw.transparent&&draw.detail==NativeSurfaceDraw::Detail::None) {
            auto host=hosts.find(draw.object);
            if(host!=hosts.end()&&host->second.index==UINT32_MAX)host->second={i,world};
        }
        nextInstances.push_back({draw.object,key,draw.pose,material,world,*affine,page.mesh,i});
        bounds.push_back(world);
    }
    if(!batch.empty())building=VoxelTaskScheduler::shared().submit(VoxelTaskScheduler::Kind::Lighting,[inputs=std::move(batch)] {
        BuiltMeshes ready;
        for(const auto& [key,resource]:inputs)ready.emplace(key,std::make_shared<Mesh>(resource));
        return ready;
    });
    // Compare by scene identity and stable draw order. A pose-only change
    // refits the instance tree without touching any of its shared meshes.
    const bool reordered=instances.size()!=nextInstances.size()||
        !std::equal(instances.begin(),instances.end(),nextInstances.begin(),[](const Instance& a,const Instance& b) {
            return a.object==b.object&&a.draw==b.draw;
        });
    std::vector<Change> dirty;
    if(reordered) {
        using Identity=std::pair<std::string,GeometryKey>;
        std::multimap<Identity,const Instance*> previous;
        for(const auto& instance:instances)previous.emplace(Identity{instance.object,instance.geometry},&instance);
        for(const auto& instance:nextInstances) {
            const auto matches=previous.equal_range(Identity{instance.object,instance.geometry});
            const auto match=std::find_if(matches.first,matches.second,[&](const auto& item) {
                return item.second->pose==instance.pose&&item.second->material==instance.material;
            });
            if(match!=matches.second) {
                previous.erase(match);
                continue;
            }
            const auto moved=std::find_if(matches.first,matches.second,[&](const auto& item) {
                return item.second->material==instance.material;
            });
            dirty.push_back({instance.world,moved==matches.second});
            if(moved!=matches.second) {
                dirty.push_back({moved->second->world,false});
                previous.erase(moved);
            }
        }
        for(const auto& item:previous)dirty.push_back({item.second->world,true});
        sceneBvh.build(bounds);++stats.rebuiltInstanceTree;
    } else {
        bool refit=false;
        for(size_t i=0;i<nextInstances.size();++i) {
            const auto& a=instances[i];const auto& b=nextInstances[i];
            const bool geometryChanged=a.geometry!=b.geometry,moved=a.pose!=b.pose;
            const bool invalidate=geometryChanged||a.material!=b.material;
            refit|=geometryChanged||moved;
            if(invalidate||moved) {
                dirty.push_back({a.world,invalidate});
                if(geometryChanged||moved)dirty.push_back({b.world,invalidate});
            }
        }
        if(refit){sceneBvh.refit(bounds);++stats.refittedInstanceTree;}
    }
    instances=std::move(nextInstances);
    // Retain a bounded warm set of immutable BVHs across view cuts. They
    // never enter the active tree or light a changed page until reselected.
    for(auto& [key,page]:pages)if(page.seen==frame&&page.used) {
        page.lastUse=frame;
        if(page.mesh)++stats.residentGeometry;
    }
    size_t warmTriangles=0;
    const auto keep=[&](const GeometryKey& key,const Page& page) {
        if(!page.mesh||frame-page.lastUse>24||key.indexCount/3>maxCpuLightingTriangles-warmTriangles)return false;
        warmTriangles+=key.indexCount/3;
        return true;
    };
    // Preserve the previous eviction order: prefer the current scene's
    // off-camera meshes, then spend any remaining budget on parked pages.
    for(auto& [key,page]:pages)
        if(page.seen==frame&&!page.used&&!keep(key,page))page.mesh.reset();
    for(auto it=pages.begin();it!=pages.end();) {
        auto& [key,page]=*it;
        if(page.seen!=frame) {
            if(!keep(key,page)){it=pages.erase(it);continue;}
            page.used=false;
        }
        ++it;
    }
    return dirty;
}

Hit NativeVoxelLighting::Impl::trace(const NativeVoxelScene& scene,const Ray& ray,float reach,bool shadow) const {
    Hit closestHit;
    sceneBvh.visit(ray,reach,[&](uint32_t i) {
        const auto& instance=instances[i];
        const auto& affine=instance.transform;
        const auto& mesh=*instance.mesh;
        const auto& draw=scene.draws[instance.draw];
        // The diffuse field represents opaque transport. Thin transmissive
        // surfaces are resolved by the optics pass and must not seal rooms.
        if(draw.tint[3]<=0.f||draw.transparent)return false;
        const Ray local{affine.localVector(subtract(ray.origin,affine.translation)),affine.localVector(ray.direction)};
        return mesh.bvh.visit(local,reach,[&](uint32_t triangle) {
            const auto first=size_t(triangle)*3;
            const auto& a=mesh.page->vertices[mesh.page->indices[first]];
            const auto& b=mesh.page->vertices[mesh.page->indices[first+1]];
            const auto& c=mesh.page->vertices[mesh.page->indices[first+2]];
            const auto hit=hitTriangle(local,a.position,b.position,c.position,reach);
            if(!hit)return false;
            const auto& [distance,u,v]=*hit;
            const float w=1.f-u-v;
            const std::array<float,2> uv{a.uv[0]*w+b.uv[0]*u+c.uv[0]*v,a.uv[1]*w+b.uv[1]*u+c.uv[1]*v};
            if(draw.surface[3]>0.f&&sample(scene,draw.texture,uv,{1,1,1,1})[3]*draw.tint[3]<draw.surface[3])
                return false;
            reach=distance;
            closestHit.draw=instance.draw;
            if(shadow)return true;
            closestHit.position=add(ray.origin,scale(ray.direction,distance));
            const auto normal=add(scale(a.normal,w),add(scale(b.normal,u),scale(c.normal,v)));
            closestHit.normal=affine.worldNormal(dot(normal,normal)>1.e-12f?normal:
                cross(subtract(b.position,a.position),subtract(c.position,a.position)));
            closestHit.uv=uv;
            return false;
        });
    });
    return closestHit;
}

Vec3 NativeVoxelLighting::Impl::directDiffuse(const NativeVoxelScene& scene,const Hit& hit,
    const MaterialSample& material,Vec3& solar,bool& sunVisible) const {
    const float incidence=std::max(0.f,dot(hit.normal,sun));
    sunVisible=incidence>0.f&&trace(scene,{add(hit.position,scale(hit.normal,rayEpsilon)),sun},
        shadowReach,true).draw==UINT32_MAX;
    solar=sunVisible?scale(material.diffuse,incidence/pi):Vec3{};
    Vec3 incident{};
    // Match the native direct pass. Trace the finite segment only, so
    // geometry behind the light cannot suppress a wall's diffuse bounce.
    for(const auto& lamp:lamps) {
        const auto delta=subtract(lamp.position,hit.position);
        const float d2=dot(delta,delta);
        if(d2<=1.e-12f||d2>=lamp.rangeM*lamp.rangeM||dot(hit.normal,delta)<=0.f)continue;
        const float distance=std::sqrt(d2);
        const auto origin=add(hit.position,scale(hit.normal,rayEpsilon));
        const auto segment=subtract(lamp.position,origin);
        const float reach=std::sqrt(dot(segment,segment));
        if(reach>rayEpsilon&&trace(scene,{origin,scale(segment,1.f/reach)},reach,true).draw!=UINT32_MAX)continue;
        const float t=std::clamp((1.f-distance/lamp.rangeM)*5.f,0.f,1.f);
        const float weight=t*t*(3.f-2.f*t)*dot(hit.normal,delta)/distance;
        incident=add(incident,scale(lamp.intensity,weight/std::max(d2,lamp.radiusM*lamp.radiusM)));
    }
    return multiply(material.diffuse,scale(incident,1.f/pi));
}

Probe NativeVoxelLighting::Impl::integrate(const NativeVoxelScene& scene,const ProbeKey& key) const {
    const auto point=probePosition(key);
    Probe probe;
    auto& result=probe.lighting;
    result.diffuse={};
    std::array<float,6> cosineSums{},reflectionSums{};
    constexpr float goldenAngle=2.399963229728653f;
    uint32_t seed=key.tier+1;
    for(auto axis:key.cell)seed=(seed^uint32_t(axis))*0x9e3779b9u;
    const float spin=2.f*pi*float(seed>>8)/16777216.f;
    uint32_t backFaces=0;
    for(unsigned i=0;i<probeRays;++i) {
        const float y=1.f-2.f*(float(i)+.5f)/float(probeRays);
        const float radius=std::sqrt(std::max(0.f,1.f-y*y)),phi=goldenAngle*float(i)+spin;
        const Vec3 direction{radius*std::cos(phi),y,radius*std::sin(phi)};
        const auto hit=trace(scene,{point,direction},radianceReach);
        const bool occluded=hit.draw!=UINT32_MAX;
        Vec3 bounce{},solar{},ambient{},glossSolar{},glossSky{};
        if(occluded&&dot(hit.normal,direction)<0.f) {
            const auto material=lightMaterial(scene,hit);
            bool sunlightVisible;
            bounce=add(material.emission,directDiffuse(scene,hit,material,solar,sunlightVisible));
            const auto secondDirection=cosineDirection(hit.normal,fract(float(i)*.618033989f+.27f),2.3f*phi);
            if(std::max({material.diffuse[0],material.diffuse[1],material.diffuse[2]})>.015f) {
                const auto second=trace(scene,{add(hit.position,scale(hit.normal,rayEpsilon)),secondDirection},secondaryReach);
                Vec3 incoming{};
                if(second.draw==UINT32_MAX) {
                    const auto hemisphere=.5f+.5f*secondDirection[1];
                    ambient=scale(material.diffuse,material.ao*(.26f+.74f*hemisphere));
                } else if(dot(second.normal,secondDirection)<0.f) {
                    const auto secondMaterial=lightMaterial(scene,second);
                    bool visible;
                    Vec3 secondarySun{};
                    incoming=add(secondMaterial.emission,directDiffuse(scene,second,secondMaterial,secondarySun,visible));
                    solar=add(solar,multiply(material.diffuse,scale(secondarySun,material.ao)));
                }
                // A cosine-weighted sample already includes the diffuse
                // integral's angular factor. The material attenuates the
                // second bounce once for each actual receiver interaction.
                bounce=add(bounce,multiply(material.diffuse,scale(incoming,material.ao)));
            }
            // Keep the mirror term directional while diffusely integrated
            // emissive lighting still contributes to both fallback lobes.
            glossSolar=surfaceLobe(material.f0,hit.normal,scale(direction,-1.f),sun,glossSky,
                material.roughness,sunlightVisible);
        } else if(occluded)++backFaces;
        for(size_t face=0;face<axes.size();++face) {
            const float cosine=std::max(0.f,dot(direction,axes[face]));
            const float square=cosine*cosine;
            const float reflectionWeight=square*square*square;
            cosineSums[face]+=cosine;
            reflectionSums[face]+=reflectionWeight;
            for(size_t channel=0;channel<3;++channel) {
                result.diffuse[face][channel]+=bounce[channel]*cosine;
                result.reflection[face][channel]+=bounce[channel]*reflectionWeight;
                auto& response=probe.response[face];
                response[0][channel]+=solar[channel]*cosine;
                response[1][channel]+=ambient[channel]*cosine;
                response[2][channel]+=(solar[channel]+glossSolar[channel])*reflectionWeight;
                response[3][channel]+=(ambient[channel]+glossSky[channel])*reflectionWeight;
            }
            result.diffuse[face][3]+=occluded?0.f:cosine;
            result.reflection[face][3]+=occluded?reflectionWeight:0.f;
        }
    }
    for(size_t face=0;face<axes.size();++face) {
        for(unsigned k=0;k<4;++k)
            probe.response[face][k]=scale(probe.response[face][k],1.f/std::max(.0001f,k<2?cosineSums[face]:reflectionSums[face]));
        for(auto& value:result.diffuse[face])value/=std::max(.0001f,cosineSums[face]);
        for(auto& value:result.reflection[face])value/=std::max(.0001f,reflectionSums[face]);
    }
    probe.insideSurface=backFaces>probeRays/2;
    probe.valid=true;
    probe.refresh=false;
    return probe;
}

NativeVoxelLighting::NativeVoxelLighting():impl_(std::make_unique<Impl>()) {}
NativeVoxelLighting::~NativeVoxelLighting()=default;

void NativeVoxelLighting::publishGeometryKey(const std::shared_ptr<const NativeGeometryPage>& page,
    uint64_t digest,uint64_t second,const NativeVec3& low,const NativeVec3& high) {
    impl_->geometryKeys.insert_or_assign(page.get(),Impl::PublishedGeometry{page,
        {digest,second,page->vertices.size(),page->indices.size()},{low,high}});
}

void NativeVoxelLighting::publishTextureKey(const std::shared_ptr<const NativeTexturePage>& page,
    uint64_t digest,uint64_t second) {
    impl_->textureKeys.insert_or_assign(page.get(),std::pair{std::weak_ptr(page),appendHash(digest,second)});
}

void NativeVoxelLighting::update(const NativeVoxelScene& scene,const NativeVoxelView& view) {
    update(scene,view,false);
}

void NativeVoxelLighting::update(const NativeVoxelScene& scene,const NativeVoxelView& view,bool screenRelief) {
    auto& state=*impl_;
    state.stats={};
    ++state.frame;
    state.output.assign(scene.draws.size(),NativeDrawLighting{});
    if(!finite(view.eye)||!finite(view.sunDirection)||!finite(view.sunlight)||!finite(view.skyLight))return;
    if(state.hasPrevious&&(state.anchor!=scene.anchor||scene.timeSeconds<state.previousTime)) {
        state.instances.clear();state.probes.clear();state.pages.clear();state.sceneBvh={};
    }
    const bool lunar=view.planetaryBlend==0.f&&view.moonDirection[1]>0.f&&
        *std::max_element(view.sunlight.begin(),view.sunlight.end())==0.f&&
        *std::max_element(view.moonlight.begin(),view.moonlight.end())>0.f;
    const auto sun=unit(lunar?view.moonDirection:view.sunDirection);
    const auto& incident=lunar?view.moonlight:view.sunlight;
    const auto sunDelta=subtract(state.sun,sun);
    // Intensity, sky colour and cloud changes do not change the visibility rays.
    const bool cold=!state.hasPrevious;
    const bool lightChanged=cold||dot(sunDelta,sunDelta)>2.5e-7f;
    state.anchor=scene.anchor;state.previousTime=scene.timeSeconds;state.hasPrevious=true;
    if(lightChanged)state.sun=sun;

    // Invalidate both ends of a move, including removal. Leave distant
    // probes in the cache even if another street changes every frame.
    const auto sameLamp=[](const NativeVoxelPointLight& a,const NativeVoxelPointLight& b) {
        return a.position==b.position&&a.intensity==b.intensity&&a.rangeM==b.rangeM&&a.radiusM==b.radiusM;
    };
    std::vector<Bounds> lampChanges;
    for(size_t i=0;i<std::max(state.lamps.size(),view.pointLights.size());++i) {
        const auto record=[&](const auto& light){lampChanges.push_back(neighborhood(light.position,light.rangeM));};
        if(i<state.lamps.size()&&i<view.pointLights.size()&&sameLamp(state.lamps[i],view.pointLights[i]))continue;
        if(i<state.lamps.size())record(state.lamps[i]);
        if(i<view.pointLights.size())record(view.pointLights[i]);
    }
    state.lamps=view.pointLights;
    using Clock=std::chrono::steady_clock;
    const bool profile=std::getenv("VSGRAYSIM_NATIVE_CPU_STAGE_TIMINGS")!=nullptr;
    auto mark=[&] {return profile?Clock::now():Clock::time_point{};};
    const auto start=mark();
    const auto dirty=state.prepare(scene,view.eye,screenRelief);
    const auto prepared=mark();
    // The two eight-corner segments stay inside the coarsest grid
    // neighbourhood of their exact origin. A tile entering the far side
    // of the view cannot change line-of-sight in an unrelated building.
    // For large edits discard everything instead of a quadratic search.
    if(cold||dirty.size()>32)state.links.clear();
    state.links.resize(scene.draws.size());
    if(!cold&&!dirty.empty()&&dirty.size()<=32)for(auto& link:state.links) {
        if(!link.known)continue;
        const auto box=neighborhood(link.origin,probeSpacing.back()+2.f*rayEpsilon);
        for(const auto& change:dirty)if(overlap(change.bounds,box)) {
            link.known=link.blocked=0;
            break;
        }
    }
    if(!dirty.empty()||!lampChanges.empty()||lightChanged)for(auto& [key,probe]:state.probes) {
        Bounds influence=neighborhood(probePosition(key),radianceReach+secondaryReach);
        for(const auto& changed:lampChanges)if(overlap(changed,influence)) {
            probe.refresh=true;
            if(probe.valid)++state.stats.invalidatedProbes;
            probe.valid=false;
            break;
        }
        for(const auto& lamp:state.lamps) {
            const auto source=neighborhood(lamp.position,lamp.rangeM);
            if(overlap(source,influence))influence.include(neighborhood(lamp.position,0.f));
        }
        const auto towardSun=scale(state.sun,shadowReach);
        influence.include(Bounds{add(influence.low,towardSun),add(influence.high,towardSun)});
        for(const auto& change:dirty) {
            if(!overlap(change.bounds,influence))continue;
            probe.refresh=true;
            if(change.invalidate) {
                if(probe.valid)++state.stats.invalidatedProbes;
                probe.valid=false;
                break;
            }
        }
        probe.refresh|=lightChanged;
    }

    struct Receiver {uint32_t draw;Vec3 surface;std::array<ProbeCorners,2> grids;};
    std::vector<Receiver> receivers;
    std::map<ProbeKey,float> priorities;
    for(const auto& instance:state.instances) {
        auto target=closest(instance.world,view.eye);
        const auto towardEye=subtract(view.eye,target);
        const float distance=dot(towardEye,towardEye);
        if(distance>viewReach*viewReach)continue;
        // Offset toward open space before quantizing the probe field. This
        // also works on broad ground pages whose centroids can be far away.
        if(distance>1.e-6f)target=add(target,scale(unit(towardEye),.18f*probeSpacing.front()));
        if(std::any_of(target.begin(),target.end(),[](float x){return std::abs(x)>1.e12f;}))continue;
        const auto distanceM=std::sqrt(distance);
        const auto coarse=std::clamp((distanceM-14.f)/26.f,0.f,1.f);
        const std::array candidates{corners(target,0,1.f-coarse),corners(target,1,coarse)};
        for(const auto& grid:candidates)for(const auto& candidate:grid) {
            if(candidate.weight<=.001f)continue;
            const float priority=(.05f+candidate.weight)/(16.f+distance);
            auto& value=priorities[candidate.key];
            value=std::max(value,priority);
        }
        receivers.push_back({instance.draw,target,candidates});
    }

    std::vector<std::pair<ProbeKey,float>> selected(priorities.begin(),priorities.end());
    const auto compare=[](const auto& a,const auto& b) {
        return a.second==b.second?a.first<b.first:a.second>b.second;
    };
    if(selected.size()>maxProbes) {
        std::nth_element(selected.begin(),selected.begin()+maxProbes,selected.end(),compare);
        selected.resize(maxProbes);
    }
    // Only jobs that will actually be integrated need ordered priorities.
    std::vector<std::pair<ProbeKey,float>> refresh;
    for(const auto& [key,priority]:selected) {
        auto& probe=state.probes.try_emplace(key).first->second;
        probe.touched=state.frame;
        if(probe.refresh)refresh.emplace_back(key,priority*(probe.valid?.12f:1.f)*
            (1.f+.016f*float(std::min<uint64_t>(300,state.frame-probe.computed))));
    }
    const auto refreshed=std::min(refresh.size(),probesPerUpdate);
    std::partial_sort(refresh.begin(),refresh.begin()+refreshed,refresh.end(),compare);
    // All rays query the same immutable acceleration structures. Merge in
    // priority order so worker completion order cannot change the cache.
    std::array<Probe,probesPerUpdate> integrated;
    // Reuse only transport computed against the same ordered, resident scene.
    // Camera priority, aging and interpolation remain local to the receiver.
    std::array<size_t,probesPerUpdate> jobs;
    size_t count=refreshed;
    for(size_t i=0;i<count;++i)jobs[i]=i;
    for(const auto& [_,peer]:state.parked) {
        if(!count)break;
        if(!peer.hasPrevious||peer.anchor!=state.anchor||peer.sun!=state.sun||
           !std::equal(peer.lamps.begin(),peer.lamps.end(),state.lamps.begin(),state.lamps.end(),sameLamp))continue;
        const auto sameInstance=[](const Instance& a,const Instance& b) {
            return a.geometry==b.geometry&&a.pose==b.pose&&a.material==b.material&&a.object==b.object;
        };
        const bool identical=std::equal(peer.instances.begin(),peer.instances.end(),state.instances.begin(),
                                         state.instances.end(),sameInstance);
        const auto compatible=[&](const ProbeKey& key) {
            // A different camera may select additional distant pages. Test
            // both bounce segments, shadow reach and all relevant lamp paths.
            auto box=neighborhood(probePosition(key),radianceReach+secondaryReach+4.f*rayEpsilon);
            for(const auto& lamp:state.lamps)
                if(overlap(neighborhood(lamp.position,lamp.rangeM),box))box.include(lamp.position);
            const auto offset=scale(state.sun,shadowReach);
            box.include(Bounds{add(box.low,offset),add(box.high,offset)});
            auto a=peer.instances.begin();
            for(const auto& receiver:state.instances) {
                if(!overlap(receiver.world,box))continue;
                while(a!=peer.instances.end()&&!overlap(a->world,box))++a;
                if(a==peer.instances.end()||!sameInstance(*a++,receiver))return false;
            }
            return std::none_of(a,peer.instances.end(),[&](const auto& item){return overlap(item.world,box);});
        };
        size_t remaining=0;
        for(size_t n=0;n<count;++n) {
            const auto i=jobs[n];
            const auto it=peer.probes.find(refresh[i].first);
            if(it==peer.probes.end()||!it->second.valid||it->second.refresh||
               (!identical&&!compatible(refresh[i].first)))jobs[remaining++]=i;
            else integrated[i]=it->second;
        }
        count=remaining;
    }
    state.stats.sharedProbes=uint32_t(refreshed-count);
    // Persistent, sparse 4^3 bricks of six-lobe transfer. Pack only the cells
    // already requested by this update, in spatial (not camera priority) order.
    // Do not serialize frame counters, bool padding, pointers or final exposure.
    struct Brick {ProbeKey origin;std::vector<size_t> indices;bool loaded=false;};
    std::vector<Brick> bricks;
    if(count&&state.lamps.empty()&&(!lightChanged||cold)&&
       std::any_of(state.instances.begin(),state.instances.end(),[&](auto& i){return scene.draws[i.draw].terrain;})&&
       sdk::Resources::shared().enabled()){
        for(size_t n=0;n<count;++n){
            auto origin=refresh[jobs[n]].first;
            for(auto& axis:origin.cell)axis-=((axis%4)+4)%4;
            auto it=std::find_if(bricks.begin(),bricks.end(),[&](auto& b){return b.origin==origin;});
            if(it==bricks.end())it=bricks.insert(it,{origin,{}});
            it->indices.push_back(jobs[n]);
        }
    }
    const auto planned=mark();
    const auto integrateBricks=[&](size_t first,size_t end){
        static const compute::Registry registry({{"terrain.lightTransport",1,compute::Scope::Persistent,{}}});
        for(size_t n=first;n<end;++n){
            auto& block=bricks[n];
            const auto& origin=block.origin;
            auto& ids=block.indices;
            std::sort(ids.begin(),ids.end(),[&](size_t a,size_t b){return refresh[a].first<refresh[b].first;});
            // Include the full reach of both diffuse bounces and the longest
            // shadow ray, even when a caster lies outside the receiver tile.
            auto box=neighborhood(probePosition(origin),radianceReach+secondaryReach+4*rayEpsilon);
            for(auto& axis:box.high)axis+=3*probeSpacing[origin.tier];
            auto toward=scale(state.sun,shadowReach);
            box.include(Bounds{add(box.low,toward),add(box.high,toward)});
            asset::PageVersion version;
            auto addField=[&](const auto& v){version.add(std::as_bytes(std::span(&v,1)));};
            addField(state.anchor);addField(state.sun);addField(origin.cell);addField(origin.tier);
            addField(probeSpacing);addField(probeRays);addField(rayEpsilon);
            addField(radianceReach);addField(secondaryReach);addField(shadowReach);
            bool terrain=false;
            for(const auto& instance:state.instances)if(overlap(box,instance.world)){
                terrain|=scene.draws[instance.draw].terrain;
                addField(instance.geometry.vertices);addField(instance.geometry.indices);
                addField(instance.geometry.vertexCount);addField(instance.geometry.indexCount);
                addField(instance.pose);addField(instance.material);
            }
            if(!terrain){
                for(auto i:ids)integrated[i]=state.integrate(scene,refresh[i].first);
                continue;
            }
            uint64_t mask=0;
            for(auto i:ids){
                unsigned lane=0;
                for(int j=0;j<3;++j)lane=4*lane+unsigned(refresh[i].first.cell[j]-origin.cell[j]);
                mask|=uint64_t(1)<<lane;
            }
            auto plan=registry.plan({"terrain.lightTransport"},[&](auto&){
                return compute::Stamp{{version.digest,version.second,mask,std::endian::native==std::endian::little}};
            });
            constexpr size_t stride=sizeof(NativeDrawLighting)+sizeof(Transport)+1;
            const auto size=ids.size()*stride;
            auto recipe=sdk::persistentComputation(plan.jobs.back(),"terrain.lightTransport",{},size);
            bool built=false;
            auto data=sdk::Resources::shared().reuseInteractive(recipe,[&]{
                built=true;
                sdk::Resources::Bytes bytes(size);
                auto* p=bytes.data();
                for(auto i:ids){
                    auto probe=state.integrate(scene,refresh[i].first);
                    std::memcpy(p,&probe.lighting,sizeof(probe.lighting));p+=sizeof(probe.lighting);
                    std::memcpy(p,&probe.response,sizeof(probe.response));p+=sizeof(probe.response);
                    *p++=probe.insideSurface;
                }
                return bytes;
            });
            block.loaded=!built;
            const auto* p=data.data();
            for(auto i:ids){
                auto& probe=integrated[i];
                std::memcpy(&probe.lighting,p,sizeof(probe.lighting));p+=sizeof(probe.lighting);
                std::memcpy(&probe.response,p,sizeof(probe.response));p+=sizeof(probe.response);
                probe.insideSurface=*p++!=0;
                probe.valid=true;probe.refresh=false;
            }
        }
    };
    if(!bricks.empty()){
        VoxelTaskScheduler::shared().parallelFor(VoxelTaskScheduler::Kind::Lighting,bricks.size(),integrateBricks);
        for(const auto& b:bricks)if(b.loaded)state.stats.terrainProbesReused+=uint32_t(b.indices.size());
        count=0;
    }
    const auto integrate=[&](size_t first,size_t end) {
        for(size_t n=first;n<end;++n) {
            const auto i=jobs[n];
            integrated[i]=state.integrate(scene,refresh[i].first);
        }
    };
    if(count>=4)VoxelTaskScheduler::shared().parallelFor(VoxelTaskScheduler::Kind::Lighting,count,integrate);
    else integrate(0,count);
    for(size_t i=0;i<refreshed;++i) {
        integrated[i].touched=integrated[i].computed=state.frame;
        state.probes.at(refresh[i].first)=std::move(integrated[i]);
    }
    for(auto entry=state.probes.begin();entry!=state.probes.end();) {
        if(state.frame-entry->second.touched>180)entry=state.probes.erase(entry);
        else ++entry;
    }
    while(state.probes.size()>maxCachedProbes) {
        const auto oldest=std::min_element(state.probes.begin(),state.probes.end(),[](const auto& a,const auto& b) {
            return a.second.touched<b.second.touched;
        });
        state.probes.erase(oldest);
    }
    state.stats.pendingProbes=static_cast<uint32_t>(refresh.size()-refreshed);
    state.stats.residentProbes=static_cast<uint32_t>(state.probes.size());
    state.stats.refreshedProbes=static_cast<uint32_t>(refreshed);

    const auto integratedAt=mark();
    // One receiver owns exactly one draw, mask and output record. All
    // probes and both levels of BVH remain immutable until the join.
    const auto gather=[&](size_t first,size_t end) {
        for(size_t index=first;index<end;++index) {
            const auto& receiver=receivers[index];
            NativeDrawLighting result;
            Transport transport{};
            result.diffuse={};
            float weightSum=0.f;
            auto& links=state.links[receiver.draw];
            if(links.origin!=receiver.surface)links={receiver.surface};
            unsigned corner=0;
            for(const auto& grid:receiver.grids)for(const auto& candidate:grid) {
                const auto bit=1u<<corner++;
                if(candidate.weight<=.001f)continue;
                const auto entry=state.probes.find(candidate.key);
                if(entry==state.probes.end()||!entry->second.valid||entry->second.insideSurface)continue;
                if(!(links.known&bit)) {
                    const auto delta=subtract(probePosition(candidate.key),receiver.surface);
                    const float distance=std::sqrt(dot(delta,delta));
                    if(distance>2.f*rayEpsilon) {
                        const auto direction=scale(delta,1.f/distance);
                        if(state.trace(scene,{add(receiver.surface,scale(direction,rayEpsilon)),direction},
                                       distance-2.f*rayEpsilon,true).draw!=UINT32_MAX)links.blocked|=bit;
                    }
                    links.known|=bit;
                }
                if(links.blocked&bit)continue;
                weightSum+=candidate.weight;
                for(size_t face=0;face<axes.size();++face)for(size_t channel=0;channel<4;++channel) {
                    result.diffuse[face][channel]+=entry->second.lighting.diffuse[face][channel]*candidate.weight;
                    transport[face][channel]=add(transport[face][channel],scale(entry->second.response[face][channel],candidate.weight));
                    result.reflection[face][channel]+=entry->second.lighting.reflection[face][channel]*candidate.weight;
                }
            }
            // Missing or wall-occluded probes fall back continuously to the sky.
            for(auto& face:result.diffuse)face[3]+=std::max(0.f,1.f-weightSum);
            // Preserve the CPU lighting interface at regional illumination. The
            // shader only applies the local difference from that reference.
            for(size_t face=0;face<axes.size();++face) {
                const auto& t=transport[face];
                for(size_t k=0;k<4;++k)result.transport[face][k]=encodeTransfer(t[k]);
                for(size_t c=0;c<3;++c) {
                    result.diffuse[face][c]+=t[0][c]*incident[c]+t[1][c]*view.skyLight[c];
                    result.reflection[face][c]+=t[2][c]*incident[c]+t[3][c]*view.skyLight[c];
                }
            }
            state.output[receiver.draw]=result;
        }
    };
    if(receivers.size()>=64)
        VoxelTaskScheduler::shared().parallelFor(VoxelTaskScheduler::Kind::Lighting,receivers.size(),gather);
    else gather(0,receivers.size());
    for(const auto& [detail,host]:state.reliefLinks)state.output[detail]=state.output[host];
    if(profile) {
        const auto finish=mark();
        auto ms=[](auto elapsed){return std::chrono::duration<double,std::milli>(elapsed).count();};
        if(ms(finish-start)>8.)
            std::fprintf(stderr,"probe-stage %llu instances %.3f plan %.3f integrate %.3f gather %.3f changed %zu receivers %zu refresh %zu\n",
                static_cast<unsigned long long>(state.frame),ms(prepared-start),ms(planned-prepared),
                ms(integratedAt-planned),ms(finish-integratedAt),dirty.size(),receivers.size(),refreshed);
    }
}

std::span<const NativeDrawLighting> NativeVoxelLighting::draws() const {return impl_->output;}
const NativeVoxelLightingStats& NativeVoxelLighting::stats() const {return impl_->stats;}
void NativeVoxelLighting::selectView(uint64_t key) {
    if(key==impl_->selected)return;
    auto& state=static_cast<LightingViewState&>(*impl_);
    impl_->parked.emplace(impl_->selected,std::move(state));
    auto next=impl_->parked.extract(key);
    state=next.empty()?LightingViewState{}:std::move(next.mapped());
    impl_->selected=key;
}

void NativeVoxelLighting::releaseView(uint64_t key) {
    if(key==impl_->selected)reset();
    else impl_->parked.erase(key);
}

void NativeVoxelLighting::reset() {
    // Discard mutable lighting for this camera only. The next prepare
    // validates shared meshes by content before accepting worker results.
    static_cast<LightingViewState&>(*impl_)=LightingViewState{};
}

}
