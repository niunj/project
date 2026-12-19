#pragma once

#include "NativeGpuClusters.h"
#include "NativeSolidInstanceHierarchy.h"
#include <cstring>
#include <type_traits>

namespace vsgraysim::render::detail {

// Owned by one fenced frame slot. Never compare against a write-combined
// Vulkan mapping or another slot's version of the scene. Keep snapshots of
// the actual bytes, including the binding offsets, rather than trusting an
// object revision to reflect page relocation or compaction.
class VoxelGpuScene {
    template<class Record>
    class Table {
        static_assert(std::is_trivially_copyable_v<Record>);
        std::vector<Record> shadow;
    public:
        size_t publish(void* mapped, std::span<const Record> records, bool replaced) {
            const size_t valid=replaced?0:std::min(records.size(),shadow.size());
            shadow.resize(records.size());
            auto* dst=static_cast<std::byte*>(mapped);
            size_t written=0;
            const auto dirty=[&](size_t i) {
                return i>=valid||std::memcmp(&records[i],&shadow[i],sizeof(Record))!=0;
            };
            for(size_t i=0;i<records.size();) {
                if(!dirty(i)){++i;continue;}
                const size_t first=i++;
                while(i<records.size()&&dirty(i))++i;
                const size_t bytes=(i-first)*sizeof(Record);
                std::memcpy(dst+first*sizeof(Record),records.data()+first,bytes);
                std::memcpy(shadow.data()+first,records.data()+first,bytes);
                written+=bytes;
            }
            return written;
        }
    };
    Table<NativeGpuCluster> clusters;
    Table<NativeSolidHierarchyNode> nodes;
    uint64_t epoch=0;
public:
    size_t publishNodes(void* dst,std::span<const NativeSolidHierarchyNode> src,
                        uint64_t version,bool replaced) {
        if(!replaced&&epoch==version)return 0;
        const auto written=nodes.publish(dst,src,replaced);
        epoch=version;
        return written;
    }
    size_t publishClusters(void* dst,std::span<const NativeGpuCluster> src,bool replaced) {
        return clusters.publish(dst,src,replaced);
    }
};
}
