#include "Fields.h"
#include <vsgraysim/adapters/NatureProfile.h>

namespace vsgraysim::nature {
namespace {
using Json=nlohmann::json;
Json box(Region b){return {b.min.x,b.min.z,b.max.x,b.max.z};}
Region bounds(const Json& j) {
    const auto& b=j.at("bounds_xz_m");
    detail::require(b.is_array()&&b.size()==4,"invalid bounds");
    return {{b.at(0),b.at(1)},{b.at(2),b.at(3)}};
}
Json waterJson(const Water& w) {
    Json out={{"body",w.body==WaterBody::Ocean?"ocean":w.body==WaterBody::River?"river":"lake"},
            {"extinction_per_m",w.suspendedMatterPerM},{"breaking",w.breaking},{"caustics",w.caustics}};
    if(w.fetchM>0)out["fetch_m"]=w.fetchM;
    if(w.currentMps)out["current_xz_mps"]=*w.currentMps;
    return out;
}
LayerId id(const Json& j) {
    detail::require(j.at("id").is_number_unsigned(),"invalid layer ID");
    return j.at("id").get<LayerId>();
}
}
std::string Snapshot::encode() const {
    const auto& [w,t,v]=profile();
    Json j={{"format","voxel-landscape-v1"},
            {"profile",{{"water",waterJson(w)},
                        {"terrain",{{"height_blend",t.heightBlend},{"relief",t.relief},{"wet_margin_m",t.wetMarginM}}},
                        {"vegetation",{{"transmission",v.transmission},{"flexibility",v.flexibility},{"shelter",v.shelter}}}}},
            {"ground",Json::array()},{"water",Json::array()},{"plants",Json::array()}};
    if(!hasProfile())j.erase("profile");
    for(auto& [i,g]:data_->ground)
        j["ground"].push_back({{"id",i},{"bounds_xz_m",box(g.bounds)},{"material",g.material},
            {"moisture",g.moisture},{"exclude_plants",g.excludePlants},{"priority",g.priority}});
    for(auto& [i,w]:data_->water) {
        Json nodes=Json::array();
        for(auto& n:w.nodes)nodes.push_back({n.point.x,n.point.z,n.level,n.depth,n.width,n.speed});
        j["water"].push_back({{"id",i},{"optics",waterJson(w.optics)},{"nodes",std::move(nodes)},{"priority",w.priority}});
    }
    for(auto& [i,v]:data_->plants)
        j["plants"].push_back({{"id",i},{"bounds_xz_m",box(v.bounds)},{"species",v.species},
            {"coverage",v.coverage},{"height_m",v.height},{"max_slope_deg",v.maxSlopeDegrees},
            {"seed",v.seed},{"priority",v.priority}});
    return j.dump();
}
void Landscape::load(const Snapshot& expected,std::string_view doc) {
    if(expected.data_!=active_.data_)throw std::logic_error("stale landscape base");
    const auto j=Json::parse(doc);
    detail::require(j.at("format")=="voxel-landscape-v1"&&j.at("ground").is_array()&&
                    j.at("plants").is_array()&&j.at("water").is_array(),"invalid landscape document");
    Edits changes;
    if(j.contains("profile"))changes.profile=adapters::natureProfile(j.at("profile"));
    for(auto& g:j.at("ground"))
        changes.ground.push_back({id(g),bounds(g),g.at("material"),g.at("moisture"),g.at("exclude_plants"),g.at("priority")});
    for(auto& w:j.at("water")) {
        WaterLayer layer{id(w),adapters::natureProfile({{"water",w.at("optics")}}).water,{},w.at("priority")};
        detail::require(w.at("nodes").is_array(),"invalid water nodes");
        for(auto& n:w.at("nodes")) {
            detail::require(n.is_array()&&n.size()==6,"invalid water node");
            layer.nodes.push_back({{n.at(0),n.at(1)},n.at(2),n.at(3),n.at(4),n.at(5)});
        }
        changes.water.push_back(std::move(layer));
    }
    for(auto& v:j.at("plants"))
        changes.plants.push_back({id(v),bounds(v),v.at("species"),v.at("coverage"),v.at("height_m"),
                                  v.at("max_slope_deg"),v.at("seed"),v.at("priority")});
    Landscape empty;
    auto validated=empty.preview(empty.snapshot(),changes);
    auto next=std::make_shared<Snapshot::Data>(*validated.data_);
    next->parent=active_.data_;
    next->revision=active_.revision()+1;
    commit(Snapshot(next));
}
}
