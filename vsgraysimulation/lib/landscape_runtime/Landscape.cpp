#include "Fields.h"
#include <set>
#include <algorithm>
#include <tuple>

namespace vsgraysim::nature {
namespace {
using detail::require;
template<class T> const T* find(const std::map<LayerId,T>& map,LayerId id) {
    auto it=map.find(id);
    return it==map.end()?nullptr:&it->second;
}
template<class T> bool prefer(const T& candidate,const T* current) {
    return !current||std::tie(candidate.priority,candidate.id)>std::tie(current->priority,current->id);
}
}
Landscape::Landscape():active_(std::make_shared<Snapshot::Data>()){}
std::uint64_t Snapshot::revision() const {return data_->revision;}
bool Snapshot::hasProfile() const {return data_->authored;}
const Profile& Snapshot::profile() const {return data_->profile;}
const GroundLayer* Snapshot::ground(LayerId id) const {return find(data_->ground,id);}
const PlantLayer* Snapshot::plants(LayerId id) const {return find(data_->plants,id);}
const WaterLayer* Snapshot::water(LayerId id) const {return find(data_->water,id);}

Snapshot Landscape::preview(const Snapshot& base,const Edits& changes) const {
    if(base.data_!=active_.data_)throw std::logic_error("stale landscape base");
    auto next=std::make_shared<Snapshot::Data>(*base.data_);
    next->parent=base.data_;
    ++next->revision;
    if(changes.profile) {
        validate(*changes.profile);
        next->profile=*changes.profile;
        next->authored=true;
    }
    std::set<LayerId> touched;
    auto touch=[&](LayerId id){
        require(id&&touched.insert(id).second,"invalid or repeated layer ID");
    };
    for(auto id:changes.remove) {
        touch(id);
        require(next->ground.erase(id)||next->water.erase(id)||next->plants.erase(id),"unknown layer ID");
    }
    for(auto& g:changes.ground) {
        touch(g.id);
        detail::check(g.bounds);
        require(!base.water(g.id)&&!base.plants(g.id)&&!g.material.empty()&&
                g.moisture>=0&&g.moisture<=1,"invalid ground layer");
        next->ground[g.id]=g;
    }
    for(auto& w:changes.water) {
        touch(w.id);
        detail::check(w);
        require(!base.ground(w.id)&&!base.plants(w.id),"conflicting water ID");
        next->water[w.id]=w;
    }
    for(auto& v:changes.plants) {
        touch(v.id);
        detail::check(v.bounds);
        require(!base.ground(v.id)&&!base.water(v.id)&&!v.species.empty()&&v.coverage>=0&&v.coverage<=1&&
                v.height>0&&std::isfinite(v.height)&&v.maxSlopeDegrees>=0&&v.maxSlopeDegrees<=90,"invalid plant layer");
        next->plants[v.id]=v;
    }
    return Snapshot(next);
}
void Landscape::commit(const Snapshot& candidate) {
    if(candidate.data_->parent.lock()!=active_.data_)throw std::logic_error("stale landscape preview");
    previous_=active_;
    active_=candidate;
}
void Landscape::undo(const Snapshot& expected) {
    if(active_.data_!=expected.data_||!previous_)throw std::logic_error("no matching landscape undo");
    auto next=std::make_shared<Snapshot::Data>(*previous_->data_);
    next->revision=active_.revision()+1;
    next->parent=active_.data_;
    active_=Snapshot(next);
    previous_.reset();
}
std::vector<water::Zone> Snapshot::waterZones() const {
    std::vector<const WaterLayer*> sorted;
    for(auto& [id,w]:data_->water)sorted.push_back(&w);
    std::sort(sorted.begin(),sorted.end(),[](auto a,auto b){return prefer(*a,b);});
    std::vector<water::Zone> zones;
    for(auto w:sorted) {
        auto& zone=zones.emplace_back();
        zone.profile=w->optics;
        for(auto& n:w->nodes)zone.nodes.push_back({float(n.point.x),float(n.point.z),float(n.width),float(n.speed)});
    }
    return zones;
}
SurfaceSample Snapshot::sample(XZ p,float slope) const {
    require(detail::finite(p)&&slope>=0&&slope<=90,"invalid surface query");
    SurfaceSample out;
    const GroundLayer* ground=nullptr;
    for(auto& [id,g]:data_->ground)
        if(g.bounds.contains(p)&&prefer(g,ground))ground=&g;
    if(ground) {
        out.ground=ground->id;
        out.moisture=ground->moisture;
    }
    const WaterLayer* water=nullptr;
    for(auto& [id,w]:data_->water) {
        if(!prefer(w,water))continue;
        if(auto hit=detail::sampleWater(w,p)) {
            water=&w;
            out.water=hit;
        }
    }
    if(water)out.moisture=1;
    if(water||(ground&&ground->excludePlants))return out;
    const PlantLayer* plants=nullptr;
    for(auto& [id,v]:data_->plants)
        if(v.bounds.contains(p)&&slope<=v.maxSlopeDegrees&&prefer(v,plants))plants=&v;
    if(plants) {
        out.plant=plants->id;
        out.coverage=plants->coverage;
        out.plantHeight=plants->height;
    }
    return out;
}
SurfaceTile Snapshot::tile(Region bounds,unsigned n,const std::vector<float>& slope) const {
    detail::check(bounds);
    require(n>0&&n<=1024&&(slope.empty()||slope.size()==size_t(n)*n),"invalid surface tile");
    SurfaceTile out{bounds,revision(),n,{}};
    out.texels.reserve(size_t(n)*n);
    for(unsigned z=0;z<n;++z)for(unsigned x=0;x<n;++x) {
        XZ p{std::lerp(bounds.min.x,bounds.max.x,(x+.5)/n),std::lerp(bounds.min.z,bounds.max.z,(z+.5)/n)};
        out.texels.push_back(sample(p,slope.empty()?0:slope[size_t(z)*n+x]));
    }
    return out;
}
}
