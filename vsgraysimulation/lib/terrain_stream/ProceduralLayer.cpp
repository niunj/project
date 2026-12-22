#include "ProceduralLayer.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>

namespace vsgraysim::terrain {
namespace {
using namespace render;
using namespace procedural;
constexpr std::array names{"siding","flashing","frame","glazing","concrete","shutter","drain",
                           "stone","ice","bark","paving"};
static_assert(names.size()==unsigned(Finish::Count));
using Pages=std::map<unsigned,NativeGeometryPage>;
void appendParts(Pages& pages,const std::vector<Patch>& parts) {
    for(const auto& part:parts) {
        auto& g=pages[unsigned(part.finish)];
        const auto start=uint32_t(g.vertices.size());
        const auto& p=part.corners;
        Point n;
        for(int i=0;i<3;i++) {
            int j=(i+1)%3,k=(i+2)%3;
            n[i]=(p[1][j]-p[0][j])*(p[3][k]-p[0][k])-(p[1][k]-p[0][k])*(p[3][j]-p[0][j]);
        }
        float length=std::hypot(n[0],n[1],n[2]);
        if(!(length>1e-8f))throw std::invalid_argument("degenerate presentation patch");
        for(auto& v:n)v/=length;
        const auto& uv=part.uv;
        for(unsigned i=0;i<4;i++)g.vertices.push_back({p[i],n,{uv[i==1||i==2?2:0],uv[i<2?3:1]}});
        for(auto i:{0u,1u,2u,0u,2u,3u})g.indices.push_back(start+i);
    }
}
}
ProceduralLayer::ProceduralLayer(const std::filesystem::path& path,const std::array<double,4>& anchor,
                               const std::function<Texture(const std::filesystem::path&)>& decode) {
    using Json=nlohmann::json;
    const auto doc=Json::parse(std::ifstream(path));
    const auto& halls=doc.at("halls");
    const auto& sites=doc.at("sites");
    if(doc.at("format")!="procedural-world-v1"||doc.at("anchor").get<std::array<double,4>>()!=anchor||
       !halls.is_array()||halls.size()>256||!sites.is_array()||sites.size()>30000)
        throw std::invalid_argument("invalid procedural world or chart");
    const auto root=path.parent_path();
    const auto& materials=doc.at("materials");
    std::set<std::string> seen;
    size_t patches=0;
    auto publish=[&](Group group,Pages& pages) {
        for(auto& [slot,g]:pages) {
            patches+=g.vertices.size()/4;
            if(patches>500000)throw std::invalid_argument("procedural patch limit exceeded");
            auto& m=palette_.at(slot);
            if(!m.texture) {
                const auto& entry=materials.at(names.at(slot));
                m.surface[1]=entry.at("roughness");
                m.surface[2]=entry.at("metalness");
                if(!(m.surface[1]>=0&&m.surface[1]<=1&&m.surface[2]>=0&&m.surface[2]<=1))
                    throw std::invalid_argument("invalid procedural material");
                m.texture=decode(root/entry.at("albedo").get<std::string>());
            }
            g.sphere=nativePageSphere(g);
            validateNativeGeometryPage(g);
            group.pages.emplace_back(slot,std::make_shared<const NativeGeometryPage>(std::move(g)));
        }
        groups_.push_back(std::move(group));
    };
    for(const auto& h:halls) {
        const auto id=h.at("id").get<std::string>();
        if(id.empty()||!seen.insert(id).second)throw std::invalid_argument("duplicate industrial host");
        Hall building{h.at("center").get<Point>(),h.at("length"),h.at("width"),h.at("eaves"),
                      h.at("yaw"),h.at("ground").get<std::array<float,4>>(),h.at("module")};
        if(h.contains("aprons")) {
            if(h.at("aprons").size()!=2)throw std::invalid_argument("expected two entrances");
            for(unsigned i=0;i<2;i++) {
                const auto& a=h.at("aprons").at(i);
                if(a.is_null())continue;
                building.aprons[i]={a.at("columns"),a.at("rows"),a.at("depth"),
                                    a.at("heights").get<std::vector<float>>()};
            }
        }
        Pages pages;
        appendParts(pages,envelope(building));
        publish({id,"envelope/"+id,building.center,{}},pages);
    }
    // Serialize by tile in the producer. Release temporary vectors before
    // reading the next tile, and bind every material at most once per view.
    std::pair<int,int> last{};
    Pages pages;
    auto flush=[&]{
        if(pages.empty())return;
        auto [x,z]=last;
        publish({"","habitat/"+std::to_string(x)+"/"+std::to_string(z),{},{}},pages);
        pages.clear();
    };
    for(const auto& item:sites) {
        if(!item.is_array()||item.size()!=8||!item[6].is_number_unsigned()||item[6]>2u)
            throw std::invalid_argument("invalid habitat site");
        Site site{{item[0],item[1],item[2]},item[3],item[4],item[5],Cover(item[6].get<unsigned>()),item[7]};
        const auto pieces=groundCluster(site);
        std::pair tile{int(std::floor(site.center[0]/64)),int(std::floor(site.center[2]/64))};
        if(!pages.empty()&&tile!=last) {
            if(tile<last)throw std::invalid_argument("unsorted habitat tile");
            flush();
        }
        last=tile;
        appendParts(pages,pieces);
        if(pages.size()>4)throw std::invalid_argument("unexpected site materials");
    }
    flush();
}
void ProceduralLayer::append(NativeVoxelScene& scene,const NativeVoxelView& view)const {
    std::array<uint32_t,names.size()> bound;
    bound.fill(UINT32_MAX);
    for(const auto& group:groups_) {
        if(!group.parent.empty()) {
            // Static registered shells only. Never leave an orphan at the old
            // location if its parent is removed or moved in the simulation.
            auto it=std::find_if(scene.solids.begin(),scene.solids.end(),
                [&](const auto& body){return body.object==group.parent;});
            if(it==scene.solids.end())continue;
            bool aligned=true;
            for(int i=0;i<3;i++) {
                aligned&=std::abs(it->pose[12+i]-group.center[i])<.02f;
                for(int j=0;j<3;j++)aligned&=std::abs(it->pose[i*4+j]-float(i==j))<.001f;
            }
            if(!aligned)continue;
        }
        for(const auto& [slot,page]:group.pages) {
            const auto& b=page->sphere;
            const auto range=group.parent.empty()?135.f:710.f;
            if(std::hypot(view.eye[0]-b[0],view.eye[1]-b[1],view.eye[2]-b[2])>range+b[3])continue;
            const auto& m=palette_[slot];
            if(bound[slot]==UINT32_MAX) {
                bound[slot]=uint32_t(scene.textures.size());
                scene.textures.push_back(m.texture);
            }
            NativeSurfaceDraw draw;
            draw.object=group.key;
            draw.geometry=uint32_t(scene.geometry.size());
            draw.texture=bound[slot];
            draw.surface=m.surface;
            scene.geometry.push_back(page);
            scene.draws.push_back(std::move(draw));
        }
    }
}
}
