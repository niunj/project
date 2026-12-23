#pragma once

#include "VoxelVisualSubdivision.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>
#include <nlohmann/json.hpp>

namespace vsgraysim::earth::detail {

// Half-open ranges in the authoritative lattice. The display directory only
// covers the selected parents, never the object's full fine bounding box.
struct VisualRegion {
    std::array<int,3> first{},size{};
    uint32_t factor{};
    bool contains(const std::array<uint32_t,3>& p) const {
        for(int i=0;i<3;++i)
            if(p[i]<uint32_t(first[i])||p[i]>=uint32_t(first[i]+size[i]))return false;
        return true;
    }
};

template<class Origin>
std::vector<VisualRegion> visualRegions(const nlohmann::json& data,const std::array<int,3>& dims,
                                        const Origin& origin,double pitch,uint32_t base) {
    std::vector<VisualRegion> result;
    const bool multiple=data.contains("visual_detail_regions");
    if(!multiple&&!data.contains("visual_detail_region"))return result;
    const auto& entries=data.at(multiple?"visual_detail_regions":"visual_detail_region");
    if(multiple&&(data.contains("visual_detail_region")||!entries.is_array()||entries.empty()||entries.size()>16))
        throw std::invalid_argument("visual_detail_regions requires 1..16 exclusive regions");
    uint64_t totalPages=0;
    for(size_t n=0;n<(multiple?entries.size():1);++n) {
        const auto& entry=multiple?entries.at(n):entries;
        const auto& low=entry.at("min_m");
        const auto& high=entry.at("max_m");
        const auto& factor=entry.at("subdivision");
        if(!factor.is_number_integer()||factor.get<double>()<=base||factor.get<double>()>32||
           !std::has_single_bit(factor.get<unsigned>())||base<2||!low.is_array()||low.size()!=3||
           !high.is_array()||high.size()!=3)
            throw std::invalid_argument("visual_detail_region requires a finer power of two up to 32 and two triples");
        VisualRegion region;
        region.factor=factor.get<unsigned>();
        uint64_t pages=1;
        for(int axis=0;axis<3;++axis) {
            auto index=[&](const auto& value) {
                const auto x=value.template get<double>();
                if(!std::isfinite(x))throw std::invalid_argument("nonfinite visual_detail_region");
                return int(std::clamp(std::ceil((x-origin[axis])/pitch-.5),0.,double(dims[axis])));
            };
            region.first[axis]=index(low[axis]);
            region.size[axis]=index(high[axis])-region.first[axis];
            if(region.size[axis]<=0)throw std::invalid_argument("empty visual_detail_region");
            pages*=(uint64_t(region.size[axis])*region.factor+7)/8;
        }
        if(!supportsVisualVoxelSubdivision(region.size,region.factor)||(totalPages+=pages)>1'000'000)
            throw std::invalid_argument("visual_detail_regions exceed the local directory budget");
        for(const auto& previous:result) {
            bool overlap=true;
            for(int i=0;i<3;++i)
                overlap&=previous.first[i]<region.first[i]+region.size[i]&&region.first[i]<previous.first[i]+previous.size[i];
            if(overlap)throw std::invalid_argument("overlapping visual_detail_regions share a parent cell");
        }
        result.push_back(region);
    }
    return result;
}
}
