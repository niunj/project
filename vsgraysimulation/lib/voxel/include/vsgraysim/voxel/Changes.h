#pragma once

#include <utility>

namespace vsgraysim::voxel {

// Compare two pinned, ordered instance maps on demand. No per-frame index,
// string copies, or changes for unmodified objects. Keys retain their full
// type (including source IDs from external assets), never pointer hashes.
struct ChangeFlags {
    bool geometry=false,material=false,pose=false;
    explicit operator bool() const noexcept {return geometry||material||pose;}
};
enum class ChangeKind {Added,Updated,Removed};

// Both maps must use the same ordering. classify is called for common keys
// only. A caller may inspect immutable page deltas in the visit callback.
template<class Map,class Classify,class Visit>
void visitObjectChanges(const Map& before,const Map& after,Classify&& classify,Visit&& visit) {
    if(&before==&after)return;
    const auto less=before.key_comp();
    auto old=before.begin(),now=after.begin();
    while(old!=before.end()||now!=after.end()) {
        if(now==after.end()||(old!=before.end()&&less(old->first,now->first))) {
            visit(old->first,ChangeKind::Removed,ChangeFlags{});
            ++old;
        } else if(old==before.end()||less(now->first,old->first)) {
            visit(now->first,ChangeKind::Added,ChangeFlags{});
            ++now;
        } else {
            const ChangeFlags changes=classify(old->second,now->second);
            if(changes)visit(now->first,ChangeKind::Updated,changes);
            ++old;
            ++now;
        }
    }
}
}
