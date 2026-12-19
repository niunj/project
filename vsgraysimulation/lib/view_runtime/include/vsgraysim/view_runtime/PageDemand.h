#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

namespace vsgraysim::view_runtime {
// Bounded GPU shortlists. Preserve tie order and avoid allocating a tree per
// camera. The source decides how many items to admit after the union.
template<class Hint>
std::size_t mergeRequests(std::vector<Hint>& merged,const std::vector<Hint>& incoming) {
    std::size_t duplicates=0;
    for(const auto& candidate:incoming) {
        auto pos=std::find_if(merged.begin(),merged.end(),[&](const auto& a){return a.key==candidate.key;});
        if(pos==merged.end())merged.push_back(candidate);
        else {pos->priority=std::max(pos->priority,candidate.priority);++duplicates;}
    }
    return duplicates;
}
template<class Hint>
void prioritize(std::vector<Hint>& requests) {
    std::stable_sort(requests.begin(),requests.end(),[](const auto& a,const auto& b){return a.priority>b.priority;});
}
template<class Key>
void uniquePages(std::vector<Key>& pages) {
    std::sort(pages.begin(),pages.end());
    pages.erase(std::unique(pages.begin(),pages.end()),pages.end());
}
}
