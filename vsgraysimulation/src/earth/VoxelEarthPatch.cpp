#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <vsgraysim/earth/EarthDataService.h>
#include <vsgraysim/earth/VoxelScene.h>
#include "VoxelTerrain.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace vsgraysim::earth {
namespace {
using json=nlohmann::json;
// Clipping a triangle by two parallel cell planes produces at most five points.
struct Polygon {
    std::array<glm::dvec3,6> points;
    size_t count=0;
    Polygon()=default;
    Polygon(std::initializer_list<glm::dvec3> vertices) {
        for(const auto& vertex:vertices) push(vertex);
    }
    void push(const glm::dvec3& point) {
        if(count==points.size())throw std::logic_error("Earth cell clip exceeded polygon capacity");
        points[count++]=point;
    }
    const glm::dvec3* begin()const{return points.data();}
    const glm::dvec3* end()const{return begin()+count;}
    const glm::dvec3& operator[](size_t i)const{return points[i];}
};
int integer(const json& value,int low,int high,const char* name) {
    if(!value.is_number_integer()||value.get<double>()<low||value.get<double>()>high)
        throw std::invalid_argument(std::string("invalid Earth patch ")+name);
    return value.get<int>();
}
double number(const json& value,double low,double high,const char* name) {
    const double v=value.get<double>();
    if(!std::isfinite(v)||v<low||v>high)throw std::invalid_argument(std::string("invalid Earth patch ")+name);
    return v;
}
struct PatchMesh final : EarthSurfaceSnapshot {
    struct Tile {
        std::vector<glm::dvec3> vertices;
        std::vector<uint32_t> indices,owners,rowEnds;
        std::vector<uint8_t> roles,seam,stitchNormal;
        std::vector<glm::vec3> normals;
    };
    std::shared_ptr<const VoxelTerrain> occupancy;
    const VoxelEarthPatch* patch=nullptr;
    std::string mode;bool rigid=false;uint32_t ownerCell=0;
    std::vector<uint8_t> vertexRoles;
    std::vector<uint8_t> stitchNormal;
    std::vector<std::shared_ptr<const Tile>> tiles;
    VoxelEarthTriangleBlocks triangleBlocks;
    bool fullAtlas=false;
    VoxelEarthMeshStats stats;
    struct VertexKey {
        std::array<int64_t,3> p; int face;
        bool operator==(const VertexKey& other)const{return p==other.p&&face==other.face;}
    };
    struct VertexHash {
        size_t operator()(const VertexKey& k)const {
            size_t h=unsigned(k.face);for(auto v:k.p)h^=std::hash<int64_t>{}(v)+0x9e3779b9+(h<<6)+(h>>2);return h;
        }
    };
    static VertexKey vertexKey(const glm::dvec3& p,int face) {
        return {{std::llround(p.x*1e7),std::llround(p.y*1e7),std::llround(p.z*1e7)},face};
    }
    std::unordered_map<VertexKey,uint32_t,VertexHash> sharedVertices;
    EarthBackend backend()const override{return mode=="voxel"?EarthBackend::Voxel:EarthBackend::Heightfield;}
    void triangle(glm::dvec3 a,glm::dvec3 b,glm::dvec3 c,const glm::dvec3& outward,bool smooth=false) {
        const auto normal=glm::cross(b-a,c-a);
        if(glm::length(normal)<1e-12)return;
        if(glm::dot(normal,outward)<0)std::swap(b,c);
        if(indices_.size()+3>12'000'000)throw std::runtime_error("Earth patch exceeds 4M canonical triangles; reduce working set or HD subdivisions");
        // Share only vertices with the same surface role. A DEM cap must not
        // share normals with an excavation wall or its newly exposed floor.
        const int face=smooth?0:outward.y>.5?1:outward.y<-.5?2:outward.x>.5?3:outward.x<-.5?4:outward.z>.5?5:6;
        for(const auto& p:{a,b,c}) {
            const auto key=vertexKey(p,face);
            auto [it,inserted]=sharedVertices.emplace(key,uint32_t(vertices_.size()));
            if(inserted) {
                if(vertices_.size()>=2'000'000)throw std::runtime_error("Earth patch exceeds 2M canonical surface vertices; reduce working set or HD subdivisions");
                vertices_.push_back(p);vertexRoles.push_back(uint8_t(face));
            }
            indices_.push_back(it->second);
        }
        triangle_cells_.push_back(ownerCell);
    }
    uint32_t indexCount()const {return uint32_t(indices_.size());}
    template<typename Smooth>
    std::shared_ptr<const Tile> sealTile(std::vector<uint32_t> rows,double x0,double x1,double z0,double z1,double cell,const Smooth& smooth) {
        auto tile=std::make_shared<Tile>();
        tile->vertices=std::move(vertices_);tile->indices=std::move(indices_);
        tile->owners=std::move(triangle_cells_);tile->roles=std::move(vertexRoles);tile->rowEnds=std::move(rows);
        tile->seam.reserve(tile->vertices.size());
        tile->stitchNormal.reserve(tile->vertices.size());
        tile->normals.resize(tile->vertices.size(),glm::vec3(0,0,0));
        constexpr double margin=2e-7; // include the original 1e-7 weld tolerance
        for(const auto& p:tile->vertices) {
            const auto onEdge=[&](double tolerance){return p.x<=x0+tolerance||p.x>=x1-tolerance||p.z<=z0+tolerance||p.z>=z1-tolerance;};
            tile->seam.push_back(onEdge(margin));
            // A welded edge can also move a contributing triangle's other
            // vertex by the existing weld tolerance. Refinish its full one-cell band.
            tile->stitchNormal.push_back(onEdge(cell+margin));
        }
        for(size_t i=0;i<tile->indices.size();i+=3) {
            const auto a=tile->indices[i],b=tile->indices[i+1],c=tile->indices[i+2];
            if(tile->stitchNormal[a]&&tile->stitchNormal[b]&&tile->stitchNormal[c])continue;
            const auto area=glm::cross(tile->vertices[b]-tile->vertices[a],tile->vertices[c]-tile->vertices[a]);
            if(glm::dot(area,area)<1e-24)continue;
            for(auto index:{a,b,c})if(!tile->stitchNormal[index])tile->normals[index]+=glm::vec3(area);
        }
        for(size_t i=0;i<tile->vertices.size();++i)if(!tile->stitchNormal[i])
            smooth(tile->vertices[i],tile->roles[i],tile->normals[i]);
        return tile;
    }
    void stitchTiles(int columns,int rows) {
        size_t vertices=0,indices=0;
        std::vector<std::vector<uint32_t>> remap;
        remap.reserve(tiles.size());
        constexpr auto unseen=std::numeric_limits<uint32_t>::max();
        for(const auto& tile:tiles) {
            vertices+=tile->vertices.size();indices+=tile->indices.size();
            remap.emplace_back(tile->vertices.size(),unseen);
        }
        if(indices>12'000'000)throw std::runtime_error("Earth patch exceeds 4M canonical triangles; reduce working set or HD subdivisions");
        vertices_.reserve(std::min(vertices,size_t(2'000'000)));vertexRoles.reserve(vertices_.capacity());
        surface_normals.reserve(vertices_.capacity());stitchNormal.reserve(vertices_.capacity());
        indices_.reserve(indices);triangle_cells_.reserve(indices/3);
        triangleBlocks.resize(tiles.size());
        // Keep the original global Z/X/Y visitation order. Only vertices on
        // tile seams need the global weld, including the original first owner.
        for(int tz=0;tz<rows;++tz)for(size_t row=1;row<tiles[tz*columns]->rowEnds.size();++row)
            for(int tx=0;tx<columns;++tx) {
                const auto id=tz*columns+tx;
                const auto& tile=*tiles[id];auto& mapped=remap[id];
                const auto begin=tile.rowEnds[row-1],end=tile.rowEnds[row];
                if(end!=begin)triangleBlocks[id].push_back({uint32_t(indices_.size()/3),(end-begin)/3});
                for(auto i=begin;i<end;++i) {
                    const auto index=tile.indices[i];auto& final=mapped[index];
                    if(final==unseen) {
                        final=uint32_t(vertices_.size());
                        const auto& p=tile.vertices[index];const auto role=tile.roles[index];
                        if(tile.seam[index])final=sharedVertices.try_emplace(vertexKey(p,role),final).first->second;
                        if(final==vertices_.size()) {
                            if(final>=2'000'000)throw std::runtime_error("Earth patch exceeds 2M canonical surface vertices; reduce working set or HD subdivisions");
                            vertices_.push_back(p);vertexRoles.push_back(role);
                            surface_normals.push_back(tile.normals[index]);stitchNormal.push_back(tile.stitchNormal[index]);
                        }
                    }
                    indices_.push_back(final);
                }
                triangle_cells_.insert(triangle_cells_.end(),tile.owners.begin()+begin/3,tile.owners.begin()+end/3);
            }
    }
    template<typename Smooth>
    void finishNormals(const Smooth& smooth) {
        if(vertexRoles.empty())return;
        const bool stitched=!stitchNormal.empty();
        if(!stitched)surface_normals.resize(vertices_.size(),glm::vec3(0,0,0));
        const auto needsNormal=[&](uint32_t i){return !stitched||stitchNormal[i];};
        for(size_t i=0;i<indices_.size();i+=3) {
            const auto a=indices_[i],b=indices_[i+1],c=indices_[i+2];
            if(!needsNormal(a)&&!needsNormal(b)&&!needsNormal(c))continue;
            const auto area=glm::cross(vertices_[b]-vertices_[a],vertices_[c]-vertices_[a]);
            if(glm::dot(area,area)<1e-24)continue;
            for(auto index:{a,b,c})if(needsNormal(index))surface_normals[index]+=glm::vec3(area);
        }
        for(uint32_t i=0;i<vertices_.size();++i)if(needsNormal(i))smooth(vertices_[i],vertexRoles[i],surface_normals[i]);
        stitchNormal.clear();stitchNormal.shrink_to_fit();
    }
    void polygon(const Polygon& polygon,const glm::dvec3& outward,double flat=std::numeric_limits<double>::quiet_NaN()) {
        auto point=[&](glm::dvec3 p){if(std::isfinite(flat))p.y=flat;return p;};
        for(size_t i=1;i+1<polygon.count;++i)triangle(point(polygon[0]),point(polygon[i]),point(polygon[i+1]),outward,!std::isfinite(flat)&&outward.y>.5);
    }
    void copy(const VoxelTerrain& v){vertices_=v.vertices();indices_=v.indices();triangle_cells_=v.triangleCells();}
    void finish(double x,double z,double spanX,double spanZ) {
        sharedVertices.clear();sharedVertices.rehash(0);
        min_x=x;min_z=z;max_x=x+spanX;max_z=z+spanZ;
        min_height=std::numeric_limits<double>::infinity();max_height=-min_height;
        imagery_uv.reserve(vertices_.size());
        for(const auto& p:vertices_){min_height=std::min(min_height,p.y);max_height=std::max(max_height,p.y);imagery_uv.emplace_back(float((p.x-x)/spanX),float((p.z-z)/spanZ));}
        if(vertices_.empty())min_height=max_height=occupancy->gridOrigin().y;
        auto hash=[&](const void* data,size_t length){const auto* bytes=static_cast<const uint8_t*>(data);for(size_t i=0;i<length;++i){revision^=bytes[i];revision*=1099511628211ULL;}};
        for(const auto& p:vertices_)for(double c:{p.x,p.y,p.z})hash(&c,sizeof(c));
        hash(mode.data(),mode.size());if(!revision)revision=1;
    }
    SurfaceSample sampleLocal(double x,double z)const override {
        SurfaceSample result;result.resolution_m=resolution_m;result.revision=revision;
        glm::dvec3 hit,normal;
        if(intersectLocal({x,max_height+1,z},{0,-1,0},max_height-min_height+2,hit,normal)) {
            result.height=hit.y;result.normal=normal;result.status=provenance_assumed?SurfaceStatus::Coarse:SurfaceStatus::Ready;
        }
        return result;
    }
};
bool visitChangedVoxelColumns(const VoxelTerrain& a,const VoxelTerrain& b,const std::function<void(const VoxelBounds&)>& visit) {
    const auto dims=b.dimensions();const auto origin=b.gridOrigin();const auto step=b.resolution_m;
    if(a.dimensions()!=dims||a.gridOrigin()!=origin||a.resolution_m!=step||a.appearance()!=b.appearance())return false;
    if(&a==&b)return true;
    voxel::visitChangedColumns(a.grid(),a.cells(),b.cells(),[&](int z,int first,int x) {
        // Revisit exposed neighbor faces and their shared-vertex owners.
        visit({origin+glm::dvec3(first-2,0,z-2)*step,origin+glm::dvec3(x+2,0,z+3)*step});
    });
    return true;
}
Polygon clip(const Polygon& input,double height,bool keepAbove) {
    Polygon result;if(!input.count)return result;
    auto inside=[&](const glm::dvec3& p){return keepAbove?p.y>=height:p.y<=height;};
    auto previous=input[input.count-1];bool prev=inside(previous);
    for(const auto& p:input) {
        const bool next=inside(p);
        if(next!=prev)result.push(previous+(p-previous)*((height-previous.y)/(p.y-previous.y)));
        if(next)result.push(p);previous=p;prev=next;
    }
    return result;
}
}
void VoxelEarthPatch::validate()const {
    if(nx_<1||nz_<1||ny_<1||nx_>4096||nz_>4096||ny_>4'000'000||size_t(nx_)*nz_>4'000'000ULL/ny_||sub_<1||sub_>8||
       size_t(nx_*sub_+1)*(nz_*sub_+1)>1'050'625||heights_.size()!=size_t(nx_*sub_+1)*(nz_*sub_+1))
        throw std::invalid_argument("invalid/oversized Earth patch height field (4M cells, 1025² height samples)");
    for(double n:{x_,z_,bottom_,cell_})if(!std::isfinite(n)||std::abs(n)>1e6)throw std::invalid_argument("Earth patch outside local coordinate range");
    if(cell_<=1e-6||nx_*cell_>200000||nz_*cell_>200000)throw std::invalid_argument("invalid Earth patch cell/coverage");
    if(!seaReference_.empty()&&seaReference_.size()!=heights_.size())throw std::invalid_argument("invalid Earth sea mask");
    for(double h:seaReference_)if(!std::isfinite(h))throw std::invalid_argument("nonfinite Earth sea mask");
    for(double h:heights_)if(!std::isfinite(h)||h<=bottom_||h>bottom_+ny_*cell_+1e-7)throw std::invalid_argument("Earth patch height outside its declared volume");
    if(width_>4096||height_>4096||rgba_.size()!=size_t(width_)*height_*4||bool(width_)!=bool(height_))throw std::invalid_argument("invalid Earth patch imagery (maximum 4096²)");
    if(!materials_.is_object()||!provenance_.is_object())throw std::invalid_argument("invalid Earth patch material/provenance metadata");
    for(const auto& category:materials_.items()) {
        if(!category.value().is_object())throw std::invalid_argument("invalid Earth material category");
        for(const auto& field:category.value().items())if(!field.value().is_string()&&(!field.value().is_number()||!std::isfinite(field.value().get<double>())))throw std::invalid_argument("nonfinite Earth material parameter");
    }
    for(const auto* category:{"vis_params","lwir_params","radar_x_params","sar_c_params"})if(!materials_.contains(category))throw std::invalid_argument("missing Earth material category");
}
std::shared_ptr<const VoxelEarthPatch> VoxelEarthPatch::load(const json& source,const simcore::geo::GeoAnchor& anchor,const std::string& documentPath) {
    auto patch=std::shared_ptr<VoxelEarthPatch>(new VoxelEarthPatch);
    const auto style=source.value("voxel_surface",std::string("smooth"));if(style!="smooth"&&style!="blocks")throw std::invalid_argument("voxel_surface must be smooth or blocks");patch->smoothVoxel_=style=="smooth";
    patch->cell_=number(source.at("cell_size_m"),1e-5,1e5,"cell size");
    patch->bottom_=number(source.at("bottom_m"),-1e6,1e6,"bottom");
    patch->sub_=integer(source.value("hd_subdivisions",2),1,8,"HD subdivisions");
    const auto path=EarthDataService::resolveUri(source.at("map").get<std::string>(),documentPath);
    const auto surface=EarthDataService::loadMap(path,anchor,source.value("earth",json::object()));
    if(surface->backend()!=EarthBackend::Heightfield)throw std::invalid_argument("Earth patch requires an elevation/imagery map or local heightmap; native volumes use source.type=volume");
    patch->x_=surface->min_x;patch->z_=surface->min_z;
    auto cells=[&](double span){const double n=span/patch->cell_;if(n<1||n>4096||std::abs(n-std::round(n))>1e-7)throw std::invalid_argument("Earth patch coverage must span an integer number of voxel cells");return int(std::round(n));};
    patch->nx_=cells(surface->max_x-surface->min_x);patch->nz_=cells(surface->max_z-surface->min_z);
    if(size_t(patch->nx_*patch->sub_+1)*(patch->nz_*patch->sub_+1)>1'050'625)throw std::invalid_argument("Earth patch exceeds 1025² HD samples");
    double maximum=-std::numeric_limits<double>::infinity();bool coarse=false;
    for(int z=0;z<=patch->nz_*patch->sub_;++z)for(int x=0;x<=patch->nx_*patch->sub_;++x) {
        const auto sample=surface->sampleLocal(patch->x_+x*patch->cell_/patch->sub_,patch->z_+z*patch->cell_/patch->sub_);
        if(sample.status==SurfaceStatus::NoData)throw std::runtime_error("Earth physics working set contains elevation NoData; select complete coverage");
        coarse=coarse||sample.status==SurfaceStatus::Coarse;
        patch->heights_.push_back(sample.height);maximum=std::max(maximum,sample.height);
    }
    if(source.contains("sea_surface_mask")){const auto& mask=source.at("sea_surface_mask");auto config=source.value("earth",json::object());config["imagery_size"]=32;const auto sea=EarthDataService::loadMap(EarthDataService::resolveUri(mask.at("map").get<std::string>(),documentPath),anchor,config);patch->seaMaskEpsilon_=number(mask.value("epsilon_m",.25),0,2,"sea mask epsilon");for(int z=0;z<=patch->nz_*patch->sub_;++z)for(int x=0;x<=patch->nx_*patch->sub_;++x){const auto h=sea->sampleLocal(patch->x_+x*patch->cell_/patch->sub_,patch->z_+z*patch->cell_/patch->sub_);if(h.status==SurfaceStatus::NoData)throw std::invalid_argument("sea datum mask has NoData");patch->seaReference_.push_back(h.height);}}
    const double layers=std::ceil((maximum-patch->bottom_)/patch->cell_);
    if(layers<1||layers>4'000'000)throw std::invalid_argument("Earth patch bottom/height exceeds volume budget");
    patch->ny_=int(layers);patch->width_=surface->imagery_width;patch->height_=surface->imagery_height;patch->rgba_=surface->imagery_rgba;
    patch->materials_=surface->material_config;
    patch->provenance_={{"earth",surface->declaration},{"surface_revision",surface->revision},{"resolution_m",surface->resolution_m},
        {"provenance_assumed",surface->provenance_assumed},{"source_coarse",coarse},{"dem_spacing_m",surface->dem_spacing_m},{"imagery_spacing_m",surface->imagery_spacing_m},
        {"geo_anchor",{{"lat",anchor.lat_deg},{"lon",anchor.lon_deg},{"alt",anchor.alt_m},{"heading_deg",anchor.heading_deg}}}};
    if(!patch->seaReference_.empty())patch->provenance_["sea_surface_mask"]={{"classification","DSM height minus EGM2008 geoid <= epsilon; inferred zero-height water, not a surveyed coastline or bathymetry"},{"epsilon_m",patch->seaMaskEpsilon_}};
    patch->validate();return patch;
}
json VoxelEarthPatch::encode()const {
    static const char* hex="0123456789abcdef";std::string pixels;pixels.reserve(rgba_.size()*2);
    for(const auto byte:rgba_){pixels+=hex[byte>>4];pixels+=hex[byte&15];}
    json value={{"format","voxel-earth-patch-v1"},{"origin_m",{x_,bottom_,z_}},{"cell_size_m",cell_},{"dimensions",{nx_,ny_,nz_}},
        {"voxel_surface",smoothVoxel_?"smooth":"blocks"},{"hd_subdivisions",sub_},{"heights_m",heights_},{"imagery_size",{width_,height_}},{"imagery_rgba_hex",pixels},
        {"provenance",provenance_},{"materials",materials_}};if(!seaReference_.empty()){value["sea_reference_m"]=seaReference_;value["sea_mask_epsilon_m"]=seaMaskEpsilon_;}return value;
}
std::shared_ptr<const VoxelEarthPatch> VoxelEarthPatch::decode(const json& value) {
    if(value.at("format")!="voxel-earth-patch-v1")throw std::invalid_argument("unsupported Earth patch checkpoint");
    auto result=std::shared_ptr<VoxelEarthPatch>(new VoxelEarthPatch);
    const auto& origin=value.at("origin_m");const auto& n=value.at("dimensions");const auto& size=value.at("imagery_size");
    if(!origin.is_array()||origin.size()!=3||!n.is_array()||n.size()!=3||!size.is_array()||size.size()!=2)throw std::invalid_argument("invalid Earth patch dimensions/origin");
    result->x_=number(origin[0],-1e6,1e6,"origin");result->bottom_=number(origin[1],-1e6,1e6,"bottom");result->z_=number(origin[2],-1e6,1e6,"origin");
    result->cell_=number(value.at("cell_size_m"),1e-5,1e5,"cell size");
    result->nx_=integer(n[0],1,4096,"columns X");result->ny_=integer(n[1],1,4'000'000,"layers");result->nz_=integer(n[2],1,4096,"columns Z");
    const auto style=value.value("voxel_surface",std::string("blocks"));if(style!="smooth"&&style!="blocks")throw std::invalid_argument("invalid Earth voxel surface style");result->smoothVoxel_=style=="smooth";
    result->sub_=integer(value.at("hd_subdivisions"),1,8,"HD subdivisions");
    const auto& heights=value.at("heights_m");if(!heights.is_array()||heights.size()>1'050'625)throw std::invalid_argument("oversized Earth height checkpoint");
    result->heights_=heights.get<std::vector<double>>();if(value.contains("sea_reference_m")){result->seaReference_=value.at("sea_reference_m").get<std::vector<double>>();result->seaMaskEpsilon_=number(value.value("sea_mask_epsilon_m",.25),0,2,"sea mask epsilon");}result->width_=integer(size[0],0,4096,"imagery width");result->height_=integer(size[1],0,4096,"imagery height");
    const auto& pixels=value.at("imagery_rgba_hex").get_ref<const std::string&>();
    if(pixels.size()!=size_t(result->width_)*result->height_*8)throw std::invalid_argument("truncated Earth imagery checkpoint");
    auto nibble=[](char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;throw std::invalid_argument("invalid Earth imagery hex");};
    result->rgba_.reserve(pixels.size()/2);for(size_t i=0;i<pixels.size();i+=2)result->rgba_.push_back(uint8_t(nibble(pixels[i])*16+nibble(pixels[i+1])));
    result->provenance_=value.at("provenance");result->materials_=value.at("materials");result->validate();return result;
}
std::shared_ptr<VoxelTerrain> VoxelEarthPatch::initialVolume()const {
    std::vector<bool> occupied(size_t(nx_)*ny_*nz_,false);const int pitch=nx_*sub_+1;
    for(int z=0;z<nz_;++z)for(int x=0;x<nx_;++x) {
        double land=-1e30;for(int j=0;j<=sub_;++j)for(int i=0;i<=sub_;++i){const auto k=size_t(z*sub_+j)*pitch+x*sub_+i;if(!seaReference_.empty())land=std::max(land,heights_[k]-seaReference_[k]);}if(!seaReference_.empty()&&land<=seaMaskEpsilon_)continue;
        double maximum=bottom_;
        for(int j=0;j<=sub_;++j)for(int i=0;i<=sub_;++i)maximum=std::max(maximum,heights_[size_t(z*sub_+j)*pitch+x*sub_+i]);
        for(int y=0;y<ny_;++y)occupied[(size_t(z)*ny_+y)*nx_+x]=bottom_+y*cell_<maximum-1e-10;
    }
    return VoxelTerrain::fromOccupancy({x_,bottom_,z_},cell_,nx_,ny_,nz_,occupied,false);
}
json VoxelEarthPatch::inferredThermalMaterials(const VoxelTerrain& volume, double baseK) const {
    if (!width_ || !height_ || volume.dimensions() != std::array<int,3>{nx_,ny_,nz_})
        throw std::invalid_argument("RGB thermal classification needs a complete Earth imagery/occupancy patch");
    // Presets are engineering estimates. VIS/SWIR and radar keep their
    // authored behaviour because these entries only override thermal fields.
    const auto material = [](const char* name, double temp, double mwir, double lwir,
                             double sun, double inertia, double wet) {
        return json{{"name",name},{"temperature_k",temp},{"eps_mwir",mwir},{"eps_lwir",lwir},
            {"thermal_response",{{"solar_gain_k",sun},{"inertia_h",inertia},{"wet_cooling_k",wet}}}};
    };
    auto palette = json::array({
        material("soil / mixed",baseK,.86,.92,12,3,5),
        material("tree cover",baseK-1.1,.94,.97,6,4,2.5),
        material("low vegetation",baseK-.5,.91,.96,8,2.8,4),
        material("built / bright mineral",baseK+.8,.85,.93,16,3.4,6),
        material("inferred open water",baseK,.95,.98,3,10,0)
    });
    auto classify = [](double r, double g, double b) {
        const double brightness = (r+g+b)/3.;
        if (b > 1.16*r && g > 1.06*r && b > .92*g && brightness > .10 && brightness < .62) return 4;
        if (g > 1.065*r && g > 1.10*b) return brightness < .34 ? 1 : 2;
        const double chroma = std::max({r,g,b})-std::min({r,g,b});
        if (brightness > .46 && chroma < .18) return 3;
        return 0;
    };

    // A fixed local grid and multiple taps keep classification stable across
    // cameras, terrain display modes and scene-package page boundaries.
    std::vector<uint8_t> classes(size_t(nx_)*nz_);
    for (int z=0;z<nz_;++z) for (int x=0;x<nx_;++x) {
        std::array<unsigned,5> votes{};
        for (const double dz : {.2,.5,.8}) for (const double dx : {.2,.5,.8}) {
            const auto px = std::min(width_-1,uint32_t((x+dx)*width_/nx_));
            const auto py = std::min(height_-1,uint32_t((z+dz)*height_/nz_));
            const auto p = (size_t(py)*width_+px)*4;
            if (rgba_[p+3]) ++votes[classify(rgba_[p]/255.,rgba_[p+1]/255.,rgba_[p+2]/255.)];
        }
        const auto dominant = std::max_element(votes.begin(),votes.end());
        if (*dominant >= 5) classes[size_t(z)*nx_+x] = uint8_t(dominant-votes.begin());
    }
    auto grid = std::vector<uint8_t>(volume.cellCount());
    const auto& occupied = volume.cells();
    const int pitch = nx_*sub_+1;
    for (int z=0;z<nz_;++z) for (int x=0;x<nx_;++x) {
        const auto zone = classes[size_t(z)*nx_+x];
        if (!zone) continue;
        // A sloping DSM cap can cross several vertical cells in one column.
        // Mark every cell it intersects, leaving buried cells as soil.
        double lowest = std::numeric_limits<double>::infinity();
        for (int j=0;j<=sub_;++j) for (int i=0;i<=sub_;++i)
            lowest = std::min(lowest,heights_[size_t(z*sub_+j)*pitch+x*sub_+i]);
        const int firstSurfaceCell = std::clamp(int(std::floor((lowest-bottom_-1e-9)/cell_)),0,ny_-1);
        for (int y=firstSurfaceCell;y<ny_;++y) {
            const auto cell = (size_t(z)*ny_+y)*nx_+x;
            if (occupied[cell]) grid[cell] = zone;
            else break;
        }
    }
    auto runs = json::array();
    for (size_t first=0;first<grid.size();) {
        size_t end=first+1;
        while (end<grid.size() && grid[end]==grid[first]) ++end;
        if (grid[first]) runs.push_back({first,end-first,grid[first]});
        first=end;
    }
    return {{"palette",std::move(palette)},{"cell_runs",std::move(runs)}};
}
EarthSurfaceSnapshotPtr VoxelEarthPatch::makeSurface(std::shared_ptr<const VoxelTerrain> volume,const std::string& mode,bool rigidFragment,EarthSurfaceSnapshotPtr previous)const {
    if(mode!="hd"&&mode!="voxel")throw std::invalid_argument("Earth terrain mode must be hd or voxel");
    const auto n=volume->dimensions();const auto origin=volume->gridOrigin();
    std::array<int,3> offset{};const double bases[3]={x_,bottom_,z_};const int dims[3]={nx_,ny_,nz_};
    if(std::abs(volume->resolution_m-cell_)>cell_*1e-9)throw std::invalid_argument("Earth checkpoint occupancy cell size differs from height field");
    for(int a=0;a<3;++a) {
        const double cell=(origin[a]-bases[a])/cell_;offset[a]=int(std::round(cell));
        if(std::abs(cell-offset[a])>1e-7||offset[a]<0||offset[a]+n[a]>dims[a])throw std::invalid_argument("Earth checkpoint occupancy outside height field");
    }
    auto mesh=std::make_shared<PatchMesh>();mesh->occupancy=std::move(volume);mesh->patch=this;mesh->mode=mode;mesh->rigid=rigidFragment;
    mesh->revision=provenance_.value("surface_revision",uint64_t(1469598103934665603ULL));mesh->source=provenance_.at("earth").value("map",std::string());
    if(provenance_.contains("geo_anchor")) {
        const auto& a=provenance_.at("geo_anchor");mesh->anchor.lat_deg=a.at("lat").get<double>();mesh->anchor.lon_deg=a.at("lon").get<double>();mesh->anchor.alt_m=a.at("alt").get<double>();mesh->anchor.heading_deg=a.at("heading_deg").get<double>();
        simcore::geo::nativegeo::makeEnuToWorldMatrix(mesh->anchor);
    }
    mesh->dem_spacing_m=provenance_.value("dem_spacing_m",0.);mesh->imagery_spacing_m=provenance_.value("imagery_spacing_m",0.);
    mesh->resolution_m=(mode=="hd"||(smoothVoxel_&&!rigidFragment))?cell_/sub_:cell_;mesh->provenance_assumed=provenance_.value("provenance_assumed",false)||provenance_.value("source_coarse",false);
    mesh->imagery_width=width_;mesh->imagery_height=height_;mesh->material_config=materials_;mesh->declaration=provenance_;
    const int pitch=nx_*sub_+1,gradientRows=nz_*sub_+1;
    const double stride=cell_/sub_;
    const auto height=[&](int x,int z){return heights_[size_t(std::clamp(z,0,gradientRows-1))*pitch+std::clamp(x,0,pitch-1)];};
    const auto gradient=[&](int x,int z) {
        const int a=std::max(0,x-1),b=std::min(pitch-1,x+1),c=std::max(0,z-1),d=std::min(gradientRows-1,z+1);
        return glm::dvec3((height(b,z)-height(a,z))/((b-a)*stride),0,(height(x,d)-height(x,c))/((d-c)*stride));
    };
    const auto smooth=[&](const glm::dvec3& p,uint8_t role,glm::vec3& geometric) {
        if(glm::dot(geometric,geometric)>0)geometric=glm::normalize(geometric);
        // Only intact DEM caps can use the gradient. Cut walls and floors
        // retain the geometric normal, including at a block boundary.
        if(role!=0)return;
        const double x=std::clamp((p.x-x_)/stride,0.,double(pitch-1)),z=std::clamp((p.z-z_)/stride,0.,double(gradientRows-1));
        const int ix=std::min(pitch-2,int(x)),iz=std::min(gradientRows-2,int(z));
        const double u=x-ix,v=z-iz;
        const auto g=gradient(ix,iz)*((1-u)*(1-v))+gradient(ix+1,iz)*(u*(1-v))+gradient(ix,iz+1)*((1-u)*v)+gradient(ix+1,iz+1)*(u*v);
        const auto normal=glm::vec3(glm::normalize(glm::dvec3(-g.x,1,-g.z)));
        if(glm::dot(normal,geometric)>.7071067f)geometric=normal;
    };
    const auto begin=std::chrono::steady_clock::now();
    if(mode=="voxel"&&(!smoothVoxel_||rigidFragment))mesh->copy(*mesh->occupancy);
    else {
        const auto& occupied=mesh->occupancy->cells();
        auto solid=[&](int x,int y,int z){return x>=0&&x<n[0]&&y>=0&&y<n[1]&&z>=0&&z<n[2]&&occupied[(size_t(z)*n[1]+y)*n[0]+x];};
        auto point=[&](int x,int z){return glm::dvec3(x_+x*cell_/sub_,heights_[size_t(z)*pitch+x],z_+z*cell_/sub_);};
        const auto appendColumn=[&](PatchMesh& output,int x,int z) {
          const int gx=(x+offset[0])*sub_,gz=(z+offset[2])*sub_;
          double minimum=std::numeric_limits<double>::infinity();
          for(int j=0;j<=sub_;++j)for(int i=0;i<=sub_;++i)minimum=std::min(minimum,point(gx+i,gz+j).y);
          for(int y=0;y<n[1];++y)if(solid(x,y,z)) {
            output.ownerCell=uint32_t((size_t(z)*n[1]+y)*n[0]+x);
            const double low=origin.y+y*cell_,high=low+cell_;const int gx=(x+offset[0])*sub_,gz=(z+offset[2])*sub_;
            const bool above=solid(x,y+1,z),below=solid(x,y-1,z);
            // Entirely below the DEM, the cell's exposed cap is exactly flat.
            // Interior layers need no cap; keep side/hole generation below.
            if(high<=minimum) {
                const auto a=point(gx,gz),b=point(gx+sub_,gz),c=point(gx,gz+sub_),d=point(gx+sub_,gz+sub_);
                if(!below)output.polygon({a,c,d,b},{0,-1,0},low);
                if(!above)output.polygon({a,c,d,b},{0,1,0},high);
            } else for(int j=0;j<sub_;++j)for(int i=0;i<sub_;++i) {
                const auto a=point(gx+i,gz+j),b=point(gx+i+1,gz+j),c=point(gx+i,gz+j+1),d=point(gx+i+1,gz+j+1);
                for(const auto& tri:std::array<Polygon,2>{{{a,c,b},{b,c,d}}}) {
                    const double maxH=std::max({tri[0].y,tri[1].y,tri[2].y});if(maxH<=low+1e-10)continue;
                    auto polygon=clip(tri,low,true);
                    if(!below)output.polygon(polygon,{0,-1,0},low);
                    if(maxH<=high+1e-10)output.polygon(polygon,{0,1,0});
                    else {
                        output.polygon(clip(polygon,high,false),{0,1,0});
                        if(!above)output.polygon(clip(polygon,high,true),{0,1,0},high);
                    }
                }
            }
            auto side=[&](int ax,int az,int bx,int bz,glm::dvec3 outward) {
                for(int i=0;i<sub_;++i) {
                    const auto a=point(gx+ax*sub_+(bx-ax)*i,gz+az*sub_+(bz-az)*i);
                    const auto b=point(gx+ax*sub_+(bx-ax)*(i+1),gz+az*sub_+(bz-az)*(i+1));
                    std::array<double,4> cuts{0,1};size_t cutCount=2;
                    if(a.y!=b.y)for(double h:{low,high}) {const double t=(h-a.y)/(b.y-a.y);if(t>0&&t<1)cuts[cutCount++]=t;}
                    std::sort(cuts.begin(),cuts.begin()+cutCount);
                    for(size_t k=1;k<cutCount;++k) {
                        auto p=a+(b-a)*cuts[k-1],q=a+(b-a)*cuts[k];if(std::max(p.y,q.y)<=low+1e-10)continue;
                        p.y=std::clamp(p.y,low,high);q.y=std::clamp(q.y,low,high);
                        const glm::dvec3 p0(p.x,low,p.z),q0(q.x,low,q.z);
                        output.triangle(p0,q0,q,outward);output.triangle(p0,q,p,outward);
                    }
                }
            };
            if(!solid(x-1,y,z))side(0,0,0,1,{-1,0,0});
            if(!solid(x+1,y,z))side(1,0,1,1,{1,0,0});
            if(!solid(x,y,z-1))side(0,0,1,0,{0,0,-1});
            if(!solid(x,y,z+1))side(0,1,1,1,{0,0,1});
          }
        };
        if(rigidFragment||std::getenv("VSGRAYSIM_REFERENCE_TERRAIN_MESH")) {
            for(int z=0;z<n[2];++z)for(int x=0;x<n[0];++x)appendColumn(*mesh,x,z);
        } else {
            const int columns=std::min(n[0],8),rows=std::min(n[2],8);
            const auto xAt=[&](int tile){return tile*n[0]/columns;};
            const auto zAt=[&](int tile){return tile*n[2]/rows;};
            const auto xPosition=[&](int x){return x_+(x+offset[0])*cell_;};
            const auto zPosition=[&](int z){return z_+(z+offset[2])*cell_;};
            std::vector<bool> dirty(size_t(columns)*rows,false);
            const auto* old=dynamic_cast<const PatchMesh*>(previous.get());
            // The smooth voxel and HD paths share the same caps and walls.
            if(old&&old->patch==this&&(old->mode==mode||smoothVoxel_)&&!old->rigid&&old->tiles.size()==dirty.size()&&
               visitChangedVoxelColumns(*old->occupancy,*mesh->occupancy,[&](const VoxelBounds& changed){
                   for(int tz=0;tz<rows;++tz)if(zPosition(zAt(tz))<=changed.max.z&&zPosition(zAt(tz+1))>=changed.min.z)
                       for(int tx=0;tx<columns;++tx)if(xPosition(xAt(tx))<=changed.max.x&&xPosition(xAt(tx+1))>=changed.min.x)
                           dirty[tz*columns+tx]=true;
               })) mesh->tiles=old->tiles;
            else {
                mesh->tiles.resize(dirty.size());
                std::fill(dirty.begin(),dirty.end(),true);
            }
            for(int tz=0;tz<rows;++tz)for(int tx=0;tx<columns;++tx) {
                const auto id=tz*columns+tx;
                if(!dirty[id]){++mesh->stats.reused;continue;}
                PatchMesh local;
                std::vector<uint32_t> rowEnds{0};
                const int x0=xAt(tx),x1=xAt(tx+1),z0=zAt(tz),z1=zAt(tz+1);
                for(int z=z0;z<z1;++z) {
                    for(int x=x0;x<x1;++x)appendColumn(local,x,z);
                    rowEnds.push_back(local.indexCount());
                }
                mesh->tiles[id]=local.sealTile(std::move(rowEnds),xPosition(x0),xPosition(x1),zPosition(z0),zPosition(z1),cell_,smooth);
                ++mesh->stats.rebuilt;
            }
            const auto stitchBegin=std::chrono::steady_clock::now();
            mesh->stitchTiles(columns,rows);
            mesh->stats.stitchMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-stitchBegin).count();
        }
    }
    mesh->finishNormals(smooth);
    mesh->finish(x_,z_,nx_*cell_,nz_*cell_);
    mesh->fullAtlas=!rigidFragment&&n[0]==nx_&&n[2]==nz_;
    if(!mesh->fullAtlas&&!rgba_.empty()&&!mesh->imagery_uv.empty()){
        // Keep the original pixel grid and linear sampling, including a
        // filtering gutter. Detached pieces must not each copy a 16MiB map.
        glm::vec2 minimum(1,1),maximum(0,0);for(const auto& uv:mesh->imagery_uv)for(int a=0;a<2;++a){minimum[a]=std::min(minimum[a],uv[a]);maximum[a]=std::max(maximum[a],uv[a]);}
        const int x0=std::clamp(int(std::floor(double(minimum.x)*width_-.5))-1,0,int(width_)-1),z0=std::clamp(int(std::floor(double(minimum.y)*height_-.5))-1,0,int(height_)-1);
        const int x1=std::clamp(int(std::ceil(double(maximum.x)*width_-.5))+1,x0,int(width_)-1),z1=std::clamp(int(std::ceil(double(maximum.y)*height_-.5))+1,z0,int(height_)-1);
        mesh->imagery_width=uint32_t(x1-x0+1);mesh->imagery_height=uint32_t(z1-z0+1);mesh->imagery_rgba.resize(size_t(mesh->imagery_width)*mesh->imagery_height*4);
        for(int z=z0;z<=z1;++z)std::copy_n(rgba_.begin()+4*(size_t(z)*width_+x0),4*mesh->imagery_width,mesh->imagery_rgba.begin()+4*size_t(z-z0)*mesh->imagery_width);
        for(auto& uv:mesh->imagery_uv){uv.x=float((double(uv.x)*width_-x0)/mesh->imagery_width);uv.y=float((double(uv.y)*height_-z0)/mesh->imagery_height);}
    }else mesh->imagery_rgba=rgba_;
    // An authored surface can give uncovered voxel cuts their own soil
    // colour. Reserve a texel strip in the shared display/optical atlas so
    // road markings remain on the intact skin when a cell is removed.
    const auto declaration=provenance_.find("earth");
    if(declaration!=provenance_.end()&&declaration->contains("excavation_albedo_srgb")&&!mesh->vertexRoles.empty()&&
       mesh->imagery_width&&mesh->imagery_height<4094) {
        const auto rgb=declaration->at("excavation_albedo_srgb").get<std::array<int,3>>();
        for(auto c:rgb)if(c<0||c>255)throw std::invalid_argument("invalid excavation albedo byte");
        const auto width=mesh->imagery_width,height=mesh->imagery_height;
        mesh->imagery_height+=2;
        mesh->imagery_rgba.resize(size_t(width)*mesh->imagery_height*4);
        for(size_t i=size_t(width)*height;i<size_t(width)*mesh->imagery_height;++i) {
            for(int c=0;c<3;++c)mesh->imagery_rgba[i*4+c]=uint8_t(rgb[c]);
            mesh->imagery_rgba[i*4+3]=255;
        }
        for(size_t i=0;i<mesh->imagery_uv.size();++i) {
            auto& uv=mesh->imagery_uv[i];
            if(mesh->vertexRoles[i]==0)uv.y=float(std::clamp(double(uv.y)*height,.5,double(height)-.5)/mesh->imagery_height);
            else uv.y=float((height+1.)/mesh->imagery_height);
        }
    }
    mesh->stats.ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    return mesh;
}
const std::vector<uint8_t>* voxelEarthVertexRoles(const EarthSurfaceSnapshot& surface) {
    const auto* mesh=dynamic_cast<const PatchMesh*>(&surface);
    return mesh && mesh->vertexRoles.size()==surface.vertices().size() ? &mesh->vertexRoles : nullptr;
}
VoxelEarthMeshStats voxelEarthMeshStats(const EarthSurfaceSnapshot& surface) {
    const auto* mesh=dynamic_cast<const PatchMesh*>(&surface);
    return mesh?mesh->stats:VoxelEarthMeshStats{};
}
bool sameVoxelEarthAtlas(const EarthSurfaceSnapshot& a,const EarthSurfaceSnapshot& b) {
    const auto* first=dynamic_cast<const PatchMesh*>(&a);
    const auto* second=dynamic_cast<const PatchMesh*>(&b);
    return first&&second&&first->patch==second->patch&&first->fullAtlas&&second->fullAtlas&&
        a.imagery_width==b.imagery_width&&a.imagery_height==b.imagery_height&&a.imagery_rgba.size()==b.imagery_rgba.size();
}
const VoxelEarthTriangleBlocks* voxelEarthTriangleBlocks(const EarthSurfaceSnapshot& surface) {
    const auto* mesh=dynamic_cast<const PatchMesh*>(&surface);
    return mesh&&!mesh->triangleBlocks.empty()?&mesh->triangleBlocks:nullptr;
}
void refreshVoxelEarthObject(VoxelSceneObject& object) {
    if(!object.earth){object.geometry.reset();return;}
    if(object.terrainMode!="hd"&&object.terrainMode!="voxel")throw std::invalid_argument("invalid Earth terrain mode");
    if(object.terrainMode=="hd"&&object.body.motion!="static")throw std::invalid_argument("HD Earth terrain requires static motion; use voxel mode for moving fragments");
    auto current=std::dynamic_pointer_cast<const PatchMesh>(object.geometry);
    if(!current||current->occupancy!=object.volume||current->patch!=object.earth.get()||current->mode!=object.terrainMode||current->rigid!=(object.body.motion!="static"))
        object.geometry=object.earth->makeSurface(object.volume,object.terrainMode,object.body.motion!="static",object.geometry);
}
bool visitVoxelEarthChangedColumns(const VoxelSceneObject& before,const VoxelSceneObject& after,
                                  const std::function<void(const VoxelBounds&)>& visit) {
    if(before.id!=after.id||!before.earth||before.earth!=after.earth||before.terrainMode!=after.terrainMode||
       before.body.motion!="static"||after.body.motion!="static"||!before.volume||!after.volume)
        return false;
    return visitChangedVoxelColumns(*before.volume,*after.volume,visit);
}
bool visitVoxelEarthDisplayChanges(const VoxelSceneObject& before,const VoxelSceneObject& after,
                                   const VoxelChangeVisitor& visit) {
    if(before.id!=after.id||!before.earth||!after.earth||before.terrainMode!=after.terrainMode||
       before.body.motion!="static"||after.body.motion!="static"||!before.volume||!after.volume)
        return false;
    const auto publish=[&](const auto& box) {
        visit({{box.min.x,box.min.y,box.min.z},{box.max.x,box.max.y,box.max.z}});
    };
    if(before.earth==after.earth)return visitVoxelEarthChangedColumns(before,after,publish);

    const auto& a=*before.earth;
    const auto& b=*after.earth;
    if(a.x_!=b.x_||a.z_!=b.z_||a.bottom_!=b.bottom_||a.cell_!=b.cell_||a.nx_!=b.nx_||a.nz_!=b.nz_||
       a.ny_!=b.ny_||a.sub_!=b.sub_||a.smoothVoxel_!=b.smoothVoxel_||a.seaMaskEpsilon_!=b.seaMaskEpsilon_||
       a.seaReference_!=b.seaReference_||a.width_!=b.width_||a.height_!=b.height_||a.rgba_!=b.rgba_)
        return false;
    if(!visitChangedVoxelColumns(*before.volume,*after.volume,publish))return false;
    const int pitch=b.nx_*b.sub_+1,rows=b.nz_*b.sub_+1;
    const auto step=b.cell_/b.sub_,halo=2*b.cell_;
    // A sculpt can change the smooth cap inside a cell without changing
    // its occupancy bit. Include the neighboring normal/face owners.
    for(int z=0;z<rows;++z) {
        int first=pitch,last=-1;
        for(int x=0;x<pitch;++x)if(a.heights_[size_t(z)*pitch+x]!=b.heights_[size_t(z)*pitch+x]) {
            first=std::min(first,x);
            last=x;
        }
        if(last>=0)visit({{b.x_+first*step-halo,0,b.z_+z*step-halo},
                          {b.x_+last*step+halo,0,b.z_+z*step+halo}});
    }
    return true;
}
bool sampleVoxelTerrainHeights(const VoxelSceneSnapshot& scene,std::vector<TerrainHeightProbe>& probes) {
    for(auto& probe:probes)probe.height.reset();
    bool hasTerrain=false;
    // Walk each immutable terrain index once per batch, retaining scene tie order.
    for(const auto& [id,object]:scene.objects) {
        if(object.role!="terrain")continue;
        hasTerrain=true;
        for(auto& probe:probes) {
            const auto hit=raycastVoxelScene(scene,{probe.east,100000.,probe.south},{0.,-1.,0.},200000.,true,id);
            if(hit&&(!probe.height||hit->position.y>*probe.height))probe.height=hit->position.y;
        }
    }
    return hasTerrain;
}
void validateVoxelEarthView(const VoxelSceneSnapshot& scene,const glm::dvec3& position,const glm::dvec3& forward,
    const glm::dvec3& up,double fov,double aspect,double range) {
    std::set<const VoxelEarthPatch*> patches;
    for(const auto& [id,o]:scene.objects)if(o.earth&&o.earth->strictCoverage())patches.insert(o.earth.get());
    if(patches.empty())return;
    if(!std::isfinite(glm::length(position))||!std::isfinite(glm::length(forward))||!std::isfinite(glm::length(up))||
       glm::length(forward)<1e-12||glm::length(glm::cross(forward,up))<1e-12||!std::isfinite(fov)||fov<=0||fov>=179||!std::isfinite(aspect)||aspect<=0||!std::isfinite(range)||range<=0)
        throw std::invalid_argument("invalid Earth aperture/footprint");
    const auto f=glm::normalize(forward),r=glm::normalize(glm::cross(f,up)),u=glm::cross(r,f);
    const double tangent=std::tan(fov*3.14159265358979323846/360);
    bool downward=false,upward=false;
    for(int z:{-1,1})for(int x:{-1,1}){const auto d=f+r*(x*tangent)+u*(z*tangent/aspect);downward=downward||d.y<0;upward=upward||d.y>=0;}
    if(downward&&upward)throw std::out_of_range("strict Earth frustum crosses the horizon; select a bounded ground footprint or a sky-only view");
    for(const auto* patch:patches) {
        const auto box=patch->bounds();bool covered=position.y>=box.min.y;
        for(int z:{-1,1})for(int x:{-1,1}) {
            const auto d=glm::normalize(f+r*(x*tangent)+u*(z*tangent/aspect));
            if(d.y>=0)continue;
            const double distance=(box.min.y-position.y)/d.y;if(distance<0){covered=false;continue;}
            const auto p=position+d*distance;
            covered=covered&&p.x>=box.min.x-1e-8&&p.x<=box.max.x+1e-8&&p.z>=box.min.z-1e-8&&p.z<=box.max.z+1e-8;
        }
        if(covered)return;
    }
    // A frustum can straddle several loaded tiles. Test a conservative
    // bounding rectangle against their union, including interior holes.
    if(patches.size()>1&&downward){
        double bottom=position.y;
        std::vector<VoxelBounds> boxes;
        for(const auto* patch:patches){
            auto b=patch->bounds();
            if(b.min.y>position.y)continue;
            bottom=std::min(bottom,double(b.min.y));
            boxes.push_back(b);
        }
        double x0=position.x,x1=x0,z0=position.z,z1=z0;
        for(int z:{-1,1})for(int x:{-1,1}){
            const auto d=f+r*(x*tangent)+u*(z*tangent/aspect);
            const auto p=position+d*((bottom-position.y)/d.y);
            x0=std::min(x0,p.x);x1=std::max(x1,p.x);
            z0=std::min(z0,p.z);z1=std::max(z1,p.z);
        }
        std::vector<double> cuts{x0,x1};
        for(const auto& box:boxes)for(double edge:{box.min.x,box.max.x})
            if(edge>x0&&edge<x1)cuts.push_back(edge);
        std::sort(cuts.begin(),cuts.end());
        std::sort(boxes.begin(),boxes.end(),[](const auto& a,const auto& b){return a.min.z<b.min.z;});
        bool covered=x1>x0&&z1>z0;
        for(size_t i=1;i<cuts.size()&&covered;++i){
            if(cuts[i]==cuts[i-1])continue;
            double reach=z0;
            for(const auto& b:boxes){
                if(b.min.z>reach+1e-8)break;
                if(b.min.x<=cuts[i-1]+1e-8&&b.max.x>=cuts[i]-1e-8)
                    reach=std::max(reach,double(b.max.z));
            }
            covered=reach>=z1-1e-8;
        }
        if(covered)return;
    }
    throw std::out_of_range("Earth measurement footprint exceeds the resident physics working set; load complete coverage before measuring");
}
}
