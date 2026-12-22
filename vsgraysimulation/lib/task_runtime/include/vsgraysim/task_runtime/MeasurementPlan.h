#pragma once
#include <algorithm>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace vsgraysim::tasks {
// Pure scheduling contract. A stateful stream stays on one executor for a
// generation. Plan assignment and transport have no knowledge of scene paths.
struct MeasurementStream {
    uint32_t id;
    std::string family;
    double cost;
};
struct MeasurementPartition {
    unsigned slot;
    std::vector<uint32_t> ids;
    double load=0;
};
inline std::vector<MeasurementPartition> measurementPlan(std::vector<MeasurementStream> streams,
                                                         unsigned limit) {
    if(!limit || limit>4 || streams.empty() || streams.size()>16)
        throw std::invalid_argument("invalid measurement pool size");
    std::set<uint32_t> seen;
    for(const auto& stream:streams)
        if(!stream.id || !seen.insert(stream.id).second || stream.family.empty() ||
           !(stream.cost>0 && stream.cost<1e20))
            throw std::invalid_argument("invalid measurement stream");
    std::sort(streams.begin(),streams.end(),[](const auto& a,const auto& b){
        if(a.cost!=b.cost)return a.cost>b.cost;
        if(a.family!=b.family)return a.family<b.family;
        return a.id<b.id;
    });
    std::vector<MeasurementPartition> plan;
    for(unsigned i=0;i<std::min<size_t>(limit,streams.size());++i)plan.push_back({i,{}});
    for(const auto& stream:streams) {
        auto& slot=*std::min_element(plan.begin(),plan.end(),[](const auto& a,const auto& b){
            return a.load<b.load;
        });
        slot.ids.push_back(stream.id);
        slot.load+=stream.cost;
    }
    for(auto& slot:plan)std::sort(slot.ids.begin(),slot.ids.end());
    return plan;
}
}
