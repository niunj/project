#include <vsgraysim/render/NativeFrameGraph.h>

#include <algorithm>
#include <bit>
#include <queue>
#include <limits>
#include <stdexcept>
#include <utility>
#include <unordered_map>

namespace vsgraysim::render {
namespace {

constexpr VkAccessFlags writeAccess=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|
    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|
    VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
constexpr size_t partitionLimit=1u<<20;

bool reads(NativeGraphAccess mode) {return mode!=NativeGraphAccess::Write;}
bool writes(NativeGraphAccess mode) {return mode!=NativeGraphAccess::Read;}

void checkAccess(NativeGraphAccess mode,VkPipelineStageFlags stages,VkAccessFlags access) {
    if(mode!=NativeGraphAccess::Read&&mode!=NativeGraphAccess::Write&&mode!=NativeGraphAccess::ReadWrite)
        throw std::invalid_argument("invalid frame graph access mode");
    if(!stages||(!writes(mode)&&(access&writeAccess)))
        throw std::invalid_argument("invalid frame graph access mask or stage");
}

uint32_t extent(uint32_t origin,uint32_t count,uint32_t first,uint32_t size) {
    if(origin<first||origin-first>=size)throw std::invalid_argument("frame graph subresource is outside its import");
    const uint32_t left=size-(origin-first);
    if(count==VK_REMAINING_MIP_LEVELS)return left; // same sentinel for array layers
    if(!count||count>left)throw std::invalid_argument("invalid frame graph subresource extent");
    return count;
}

VkImageSubresourceRange normalizedRange(const NativeGraphImage& import,VkImageSubresourceRange range) {
    if(!range.aspectMask)return import.range;
    if(range.aspectMask&~import.range.aspectMask)throw std::invalid_argument("unbound frame graph image aspect");
    range.levelCount=extent(range.baseMipLevel,range.levelCount,import.range.baseMipLevel,import.range.levelCount);
    range.layerCount=extent(range.baseArrayLayer,range.layerCount,import.range.baseArrayLayer,import.range.layerCount);
    return range;
}

VkDeviceSize endOfUse(const NativeGraphBuffer& import,const NativeGraphBufferUse& use) {
    if(use.offset>=import.size)throw std::invalid_argument("frame graph buffer access is outside its import");
    const auto size=use.size==VK_WHOLE_SIZE?import.size-use.offset:use.size;
    if(!size||size>import.size-use.offset)
        throw std::invalid_argument("frame graph buffer access is outside its import");
    return use.offset+size;
}

struct Partition {
    NativeGraphImageId image;
    NativeGraphBufferId buffer;
    VkImageSubresourceRange range{};
    VkDeviceSize offset=0,size=0;
};

struct Use {
    size_t partition;
    VkPipelineStageFlags stages;
    VkAccessFlags access;
    VkImageLayout layout,finalLayout;
    NativeGraphAccess mode;
};

struct DependencyState {
    bool initialized=false;
    uint32_t writer=UINT32_MAX,layoutOwner=UINT32_MAX;
    uint64_t version=0;
    VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
    std::vector<uint32_t> readers;
};

struct MemoryState {
    VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags readerStages=0,writerStages=0,layoutStages=0;
    VkAccessFlags readerAccess=0,writerAccess=0;
    VkPipelineStageFlags visibleStage=0;
    VkAccessFlags visibleAccess=0;
    NativeGraphQueue visibleQueue=NativeGraphQueue::Graphics;
};

void appendImage(NativeGraphPassPlan& plan,VkImageMemoryBarrier barrier) {
    if(!plan.imageBarriers.empty()) {
        auto& previous=plan.imageBarriers.back();
        auto& a=previous.subresourceRange;
        const auto& b=barrier.subresourceRange;
        if(previous.image==barrier.image&&previous.srcAccessMask==barrier.srcAccessMask&&
           previous.dstAccessMask==barrier.dstAccessMask&&previous.oldLayout==barrier.oldLayout&&
           previous.newLayout==barrier.newLayout&&a.baseMipLevel==b.baseMipLevel&&a.levelCount==b.levelCount&&
           a.aspectMask==b.aspectMask&&a.baseArrayLayer+a.layerCount==b.baseArrayLayer) {
            a.layerCount+=b.layerCount;
            return;
        }
    }
    plan.imageBarriers.push_back(barrier);
}

void appendBuffer(NativeGraphPassPlan& plan,VkBufferMemoryBarrier barrier) {
    if(!plan.bufferBarriers.empty()) {
        auto& previous=plan.bufferBarriers.back();
        if(previous.buffer==barrier.buffer&&previous.srcAccessMask==barrier.srcAccessMask&&
           previous.dstAccessMask==barrier.dstAccessMask&&previous.offset+previous.size==barrier.offset) {
            previous.size+=barrier.size;
            return;
        }
    }
    plan.bufferBarriers.push_back(barrier);
}

}

NativeGraphImageId NativeFrameGraph::importImage(NativeGraphImage image) {
    const auto& range=image.range;
    if(!image.image||!range.aspectMask||!range.levelCount||!range.layerCount||
       range.levelCount>UINT32_MAX-range.baseMipLevel||range.layerCount>UINT32_MAX-range.baseArrayLayer||
       range.levelCount==VK_REMAINING_MIP_LEVELS||range.layerCount==VK_REMAINING_ARRAY_LAYERS||
       (image.access&&!image.stages)||
       std::any_of(images_.begin(),images_.end(),[&](const auto& item){return item.image==image.image;}))
        throw std::invalid_argument("invalid or duplicate frame graph image import");
    const auto index=static_cast<uint32_t>(images_.size());
    images_.push_back(image);
    return {index};
}

NativeGraphImageId NativeFrameGraph::computedImage(const compute::Key& key,NativeGraphImage image,
        const std::function<NativeGraphPass(NativeGraphImageId)>& producer) {
    constexpr auto sampled=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto stages=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if(key.value.empty()||(image.layout!=VK_IMAGE_LAYOUT_UNDEFINED&&image.layout!=sampled))
        throw std::invalid_argument("invalid computed image identity or layout");
    const auto sameRange=[](const auto& a,const auto& b) {
        return a.aspectMask==b.aspectMask&&a.baseArrayLayer==b.baseArrayLayer&&
            a.layerCount==b.layerCount&&a.baseMipLevel==b.baseMipLevel&&a.levelCount==b.levelCount;
    };
    if(auto it=products_.find(key.value);it!=products_.end()){
        const auto& old=images_[it->second.value];
        if(old.image!=image.image||!sameRange(old.range,image.range)||old.layout!=image.layout)
            throw std::invalid_argument("conflicting computed image bindings");
        return it->second;
    }
    const auto id=importImage(image);
    auto count=passes_.size();
    try {
        if(image.layout==VK_IMAGE_LAYOUT_UNDEFINED){
            if(!producer)throw std::invalid_argument("missing computed image producer");
            auto pass=producer(id);
            if(!pass.commands||pass.queue!=NativeGraphQueue::Graphics||
               std::none_of(pass.images.begin(),pass.images.end(),[&](const auto& use){
                    return use.image.value==id.value&&use.mode==NativeGraphAccess::Write&&
                        (!use.range.aspectMask||sameRange(use.range,image.range));
               }))throw std::invalid_argument("computed image requires a full graphics-queue write");
            addPass(std::move(pass));
            // Include both stages even if the first frame only has one consumer.
            addPass({"publish computed image",{{id,{},stages,VK_ACCESS_SHADER_READ_BIT,sampled}}});
        }
        products_.emplace(key.value,id);
    } catch(...) {
        passes_.resize(count);
        images_.pop_back();
        throw;
    }
    return id;
}

NativeGraphPoolId NativeFrameGraph::transientPool(std::span<const NativeGraphImage> storage) {
    if(storage.empty())throw std::invalid_argument("empty transient image pool");
    const auto r=storage.front().range;
    const auto first=uint32_t(images_.size());
    try {
        for(const auto& img:storage) {
            const auto q=img.range;
            if(q.aspectMask!=r.aspectMask||q.baseMipLevel!=r.baseMipLevel||q.levelCount!=r.levelCount||
               q.baseArrayLayer!=r.baseArrayLayer||q.layerCount!=r.layerCount)
                throw std::invalid_argument("incompatible transient image subresources");
            importImage(img);
        }
        pools_.push_back({first,uint32_t(storage.size())});
    } catch(...) {images_.resize(first);throw;}
    return {uint32_t(pools_.size()-1)};
}

NativeGraphImageId NativeFrameGraph::transientImage(NativeGraphPoolId pool) {
    const auto& storage=pools_.at(pool.value);
    const auto id=uint32_t(images_.size());
    images_.push_back({VK_NULL_HANDLE,images_[storage.first].range});
    temporaries_.emplace_back(id,pool.value);
    return {id};
}

NativeGraphBufferId NativeFrameGraph::importBuffer(NativeGraphBuffer buffer) {
    if(!buffer.buffer||!buffer.size||buffer.size==VK_WHOLE_SIZE||(buffer.access&&!buffer.stages)||
       std::any_of(buffers_.begin(),buffers_.end(),[&](const auto& item){return item.buffer==buffer.buffer;}))
        throw std::invalid_argument("invalid or duplicate frame graph buffer import");
    const auto index=static_cast<uint32_t>(buffers_.size());
    buffers_.push_back(buffer);
    return {index};
}

NativeGraphPassId NativeFrameGraph::addPass(NativeGraphPass pass) {
    for(const auto& use:pass.images){
        if(use.mode==NativeGraphAccess::Read&&use.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL&&
           (use.finalLayout==VK_IMAGE_LAYOUT_UNDEFINED||use.finalLayout==use.layout))continue;
        for(const auto& product:products_)
            if(product.second.value==use.image.value)throw std::invalid_argument("computed image is immutable");
    }
    if(pass.name.empty())throw std::invalid_argument("frame graph pass has no name");
    const auto index=static_cast<uint32_t>(passes_.size());
    passes_.push_back(std::move(pass));
    return {index};
}

NativeFramePlan NativeFrameGraph::compile() const {
    std::vector<Partition> partitions;
    std::vector<size_t> imageBases,bufferBases;
    imageBases.reserve(images_.size());
    bufferBases.reserve(buffers_.size());
    partitions.reserve(images_.size()+buffers_.size());
    std::vector<std::vector<VkDeviceSize>> boundaries;
    boundaries.reserve(buffers_.size());
    for(const auto& buffer:buffers_)boundaries.push_back({0,buffer.size});
    for(const auto& pass:passes_)for(const auto& use:pass.buffers) {
        if(use.buffer.value>=buffers_.size())throw std::invalid_argument("unbound frame graph buffer");
        const auto end=endOfUse(buffers_[use.buffer.value],use);
        auto& points=boundaries[use.buffer.value];
        if(use.offset)points.push_back(use.offset);
        if(end!=buffers_[use.buffer.value].size)points.push_back(end);
    }

    for(uint32_t i=0;i<images_.size();++i) {
        const auto range=images_[i].range;
        const uint64_t levelsAndLayers=uint64_t(range.levelCount)*range.layerCount;
        const auto aspectCount=std::popcount(range.aspectMask);
        if(levelsAndLayers>(partitionLimit-partitions.size())/aspectCount)
            throw std::runtime_error("frame graph image partition limit exceeded");
        imageBases.push_back(partitions.size());
        for(uint32_t bits=range.aspectMask;bits;bits&=bits-1) {
            const auto aspect=VkImageAspectFlags(1u<<std::countr_zero(bits));
            for(uint32_t mip=0;mip<range.levelCount;++mip)for(uint32_t layer=0;layer<range.layerCount;++layer)
                partitions.push_back({{i},{},{aspect,range.baseMipLevel+mip,1,range.baseArrayLayer+layer,1}});
        }
    }
    for(uint32_t i=0;i<buffers_.size();++i) {
        auto& points=boundaries[i];
        std::sort(points.begin(),points.end());
        points.erase(std::unique(points.begin(),points.end()),points.end());
        if(points.size()-1>partitionLimit-partitions.size())
            throw std::runtime_error("frame graph buffer partition limit exceeded");
        bufferBases.push_back(partitions.size());
        for(size_t j=1;j<points.size();++j)partitions.push_back({{},{i},{},points[j-1],points[j]-points[j-1]});
    }

    std::vector<DependencyState> resources(partitions.size());
    std::vector<MemoryState> memory(partitions.size());
    for(size_t i=0;i<partitions.size();++i) {
        const auto& p=partitions[i];
        VkPipelineStageFlags stages;
        VkAccessFlags access;
        if(p.image.value!=UINT32_MAX) {
            const auto& import=images_[p.image.value];
            resources[i].layout=memory[i].layout=import.layout;
            resources[i].initialized=import.layout!=VK_IMAGE_LAYOUT_UNDEFINED;
            stages=import.stages;access=import.access;
        } else {
            const auto& import=buffers_[p.buffer.value];
            resources[i].initialized=import.initialized;
            stages=import.stages;access=import.access;
        }
        memory[i].writerAccess=access&writeAccess;
        memory[i].readerAccess=access&~writeAccess;
        if(memory[i].writerAccess)memory[i].writerStages=stages;
        if(memory[i].readerAccess)memory[i].readerStages=stages;
        resources[i].version=resources[i].initialized?1:0;
    }

    std::vector<std::vector<Use>> uses(passes_.size());
    for(size_t i=0;i<passes_.size();++i) {
        uses[i].reserve(passes_[i].images.size()+passes_[i].buffers.size());
        for(const auto& use:passes_[i].images) {
            for(const auto& pool:pools_)
                if(use.image.value>=pool.first&&use.image.value-pool.first<pool.count)
                    throw std::invalid_argument("physical scratch images must be addressed through a logical handle");
            if(use.image.value>=images_.size())throw std::invalid_argument("unbound frame graph image");
            checkAccess(use.mode,use.stages,use.access);
            const auto& image=images_[use.image.value];
            const auto range=normalizedRange(image,use.range);
            if(use.layout==VK_IMAGE_LAYOUT_UNDEFINED&&(reads(use.mode)||use.finalLayout==VK_IMAGE_LAYOUT_UNDEFINED))
                throw std::invalid_argument("undefined frame graph layout requires an implicit render pass write");
            if(use.layout==VK_IMAGE_LAYOUT_PREINITIALIZED||use.finalLayout==VK_IMAGE_LAYOUT_PREINITIALIZED)
                throw std::invalid_argument("preinitialized layout is only valid in the frame graph import");
            const auto final=use.finalLayout==VK_IMAGE_LAYOUT_UNDEFINED?use.layout:use.finalLayout;
            for(uint32_t bits=range.aspectMask;bits;bits&=bits-1) {
                const uint32_t aspect=1u<<std::countr_zero(bits);
                const auto ordinal=std::popcount(image.range.aspectMask&(aspect-1));
                const size_t base=imageBases[use.image.value]+size_t(ordinal)*image.range.levelCount*image.range.layerCount;
                for(uint32_t mip=0;mip<range.levelCount;++mip)for(uint32_t layer=0;layer<range.layerCount;++layer) {
                    const auto mipIndex=range.baseMipLevel+mip-image.range.baseMipLevel;
                    const auto layerIndex=range.baseArrayLayer+layer-image.range.baseArrayLayer;
                    uses[i].push_back({base+size_t(mipIndex)*image.range.layerCount+layerIndex,
                                       use.stages,use.access,use.layout,final,use.mode});
                }
            }
        }
        for(const auto& use:passes_[i].buffers) {
            checkAccess(use.mode,use.stages,use.access);
            const auto end=endOfUse(buffers_[use.buffer.value],use);
            const auto& points=boundaries[use.buffer.value];
            const auto first=std::lower_bound(points.begin(),points.end(),use.offset);
            const auto last=std::lower_bound(first,points.end(),end);
            for(auto part=first;part!=last;++part)
                uses[i].push_back({bufferBases[use.buffer.value]+size_t(part-points.begin()),use.stages,use.access,
                                   VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_UNDEFINED,use.mode});
        }
        auto& resolved=uses[i];
        std::sort(resolved.begin(),resolved.end(),[](const Use& a,const Use& b){return a.partition<b.partition;});
        if(std::adjacent_find(resolved.begin(),resolved.end(),[](const Use& a,const Use& b){return a.partition==b.partition;})!=resolved.end())
            throw std::invalid_argument("overlapping accesses within one frame graph pass");
    }

    // Walk logical producer versions first. WAR, WAW and layout transitions
    // constrain surviving commands but cannot keep a dead writer alive.
    std::vector<uint32_t> writers(partitions.size(),UINT32_MAX),work;
    std::vector<std::vector<uint32_t>> inputs(passes_.size());
    std::vector<bool> live(passes_.size());
    for(uint32_t i=0;i<passes_.size();++i) {
        if(!passes_[i].discardable)work.push_back(i);
        for(auto before:passes_[i].after) {
            if(before.value>=passes_.size()||before.value==i)
                throw std::invalid_argument("invalid frame graph pass dependency");
            inputs[i].push_back(before.value);
        }
        for(const auto& use:uses[i]) {
            auto& writer=writers[use.partition];
            if(reads(use.mode)&&writer!=UINT32_MAX&&passes_[writer].discardable)inputs[i].push_back(writer);
            if(writes(use.mode))writer=i;
        }
    }
    size_t count=0;
    while(!work.empty()) {
        const auto i=work.back();
        work.pop_back();
        if(live[i])continue;
        live[i]=true;
        ++count;
        work.insert(work.end(),inputs[i].begin(),inputs[i].end());
    }
    NativeFramePlan result;
    std::vector<NativeGraphPassPlan> plans(passes_.size());
    std::vector<std::vector<uint32_t>> successors(passes_.size());
    std::vector<size_t> unresolved(passes_.size());
    std::vector<uint32_t> seen(passes_.size(),UINT32_MAX);
    for(uint32_t i=0;i<passes_.size();++i) {
        if(!live[i])continue;
        const auto& pass=passes_[i];
        auto& plan=plans[i];
        plan.id={i};plan.name=pass.name;plan.commands=pass.commands;
        plan.versions.reserve(uses[i].size());
        const auto require=[&](uint32_t before,VkPipelineStageFlags stages) {
            if(before==UINT32_MAX||before==i)return;
            if(seen[before]!=i) {
                seen[before]=i;
                plan.dependencies.push_back({before});
                successors[before].push_back(i);
            }
            // A producer may feed multiple stages in the same consumer.
            if(passes_[before].queue==pass.queue)return;
            if(pass.queue==NativeGraphQueue::Transfer)
                throw std::invalid_argument("transfer batch depends on later graphics submission");
            result.waitStages_|=stages;
        };
        for(const auto before:pass.after) {
            if(before.value>=passes_.size()||before.value==i)throw std::invalid_argument("invalid frame graph pass dependency");
            require(before.value,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        }
        for(const auto& use:uses[i]) {
            auto& resource=resources[use.partition];
            const auto& p=partitions[use.partition];
            if(reads(use.mode)&&!resource.initialized)throw std::invalid_argument("frame graph read has no producer");
            const bool layoutChange=p.image.value!=UINT32_MAX&&
                (use.layout!=resource.layout||use.finalLayout!=use.layout);
            require(resource.writer,use.stages);require(resource.layoutOwner,use.stages);
            if(writes(use.mode)||layoutChange) {
                for(auto reader:resource.readers)require(reader,use.stages);
                resource.readers.clear();
            }
            NativeGraphResourceVersion version{p.image,p.buffer,p.range,p.offset,p.size,
                                               reads(use.mode)?resource.version:0,0};
            if(writes(use.mode)) {
                resource.initialized=true;resource.writer=i;
                version.produced=++resource.version;
            } else resource.readers.push_back(i);
            if(layoutChange)resource.layoutOwner=i;
            resource.layout=use.finalLayout;
            plan.versions.push_back(version);
        }
        unresolved[i]=plan.dependencies.size();
    }

    std::priority_queue<uint32_t,std::vector<uint32_t>,std::greater<>> ready;
    for(uint32_t i=0;i<unresolved.size();++i)if(live[i]&&!unresolved[i])ready.push(i);
    result.culled_=uint32_t(passes_.size()-count);
    result.passes_.reserve(count);
    std::vector<uint32_t> order;
    order.reserve(count);
    while(!ready.empty()) {
        const auto index=ready.top();ready.pop();
        order.push_back(index);
        for(const auto next:successors[index])if(!--unresolved[next])ready.push(next);
    }
    if(order.size()!=count)throw std::invalid_argument("cycle in frame graph");

    // Colour live intervals only after pruning and ordering. Independent
    // queues can overlap in time, so never assign DMA resources here.
    std::vector<uint32_t> physical;
    result.resolved_.reserve(images_.size());
    for(const auto& image:images_)result.resolved_.push_back(image.image);
    if(!temporaries_.empty()) {
        physical.resize(images_.size());
        struct Lifetime {uint32_t first=UINT32_MAX,last=0,pool=UINT32_MAX;};
        std::vector<Lifetime> lifetimes(images_.size());
        std::vector<uint32_t> active;
        for(uint32_t i=0;i<images_.size();++i)physical[i]=i;
        for(auto [id,pool]:temporaries_)lifetimes[id].pool=pool;
        for(uint32_t n=0;n<order.size();++n)for(const auto& u:passes_[order[n]].images) {
            auto& life=lifetimes[u.image.value];
            if(life.pool==UINT32_MAX)continue;
            if(passes_[order[n]].queue!=NativeGraphQueue::Graphics)
                throw std::invalid_argument("transient image on transfer queue");
            if(life.first==UINT32_MAX){active.push_back(u.image.value);life.first=n;}
            life.last=n;
        }
        std::vector<uint32_t> until(images_.size());
        for(auto id:active) {
            const auto life=lifetimes[id];
            const auto pool=pools_[life.pool];
            uint32_t k=pool.first;
            while(k<pool.first+pool.count&&until[k]>life.first)++k;
            if(k==pool.first+pool.count)throw std::length_error("overlapping transient images exceed pool");
            if(until[k]) {
                ++result.reused_;
                auto& deps=plans[order[life.first]].dependencies;
                const auto prev=order[until[k]-1];
                if(std::none_of(deps.begin(),deps.end(),[prev](auto d){return d.value==prev;}))
                    deps.push_back({prev});
            }
            physical[id]=k;
            result.resolved_[id]=images_[k].image;
            until[k]=life.last+1;
        }
    }
    for(const auto index:order) {
        auto& plan=plans[index];
        for(const auto& use:uses[index]) {
            const auto& p=partitions[use.partition];
            auto slot=use.partition;
            if(!physical.empty()&&p.image.value!=UINT32_MAX)
                slot=imageBases[physical[p.image.value]]+(use.partition-imageBases[p.image.value]);
            auto& state=memory[slot];
            const bool image=p.image.value!=UINT32_MAX;
            const bool layoutChange=image&&(state.layout!=use.layout||use.finalLayout!=use.layout);
            const bool waitsForReaders=writes(use.mode)||layoutChange;
            const VkPipelineStageFlags source=state.writerStages|state.layoutStages|(waitsForReaders?state.readerStages:0);
            const VkAccessFlags unavailable=state.writerAccess|(waitsForReaders?state.readerAccess:0);
            // Visibility to an identical subsequent reader on this queue
            // persists up to a write or layout transition. Keep accumulating
            // all reader stages for the final WAR, even when eliding a barrier.
            const auto queue=passes_[index].queue;
            const bool visible=!waitsForReaders&&state.visibleStage==use.stages&&
                state.visibleAccess==use.access&&state.visibleQueue==queue;
            if(!visible&&(source||layoutChange)) {
                plan.sourceStages|=source?source:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                plan.targetStages|=use.stages;
                if(image&&use.layout==VK_IMAGE_LAYOUT_UNDEFINED) {
                    if(source)plan.memoryBarriers.push_back({VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,unavailable,use.access});
                } else if(image) {
                    appendImage(plan,{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,unavailable,use.access,
                        state.layout,use.layout,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,result.resolved_[p.image.value],p.range});
                } else {
                    appendBuffer(plan,{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,nullptr,unavailable,use.access,
                        VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,buffers_[p.buffer.value].buffer,p.offset,p.size});
                }
            }
            state.visibleStage=waitsForReaders?0:use.stages;
            state.visibleAccess=use.access;
            state.visibleQueue=queue;
            if(waitsForReaders) {state.readerStages=0;state.readerAccess=0;}
            if(writes(use.mode)) {state.writerStages=use.stages;state.writerAccess=use.access&writeAccess;}
            if(reads(use.mode)) {state.readerStages|=use.stages;state.readerAccess|=use.access&~writeAccess;}
            if(layoutChange)state.layoutStages=use.stages;
            state.layout=use.finalLayout;
        }
        if(passes_[index].queue==NativeGraphQueue::Transfer) {
            constexpr VkPipelineStageFlags valid=VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT|
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT|VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT|VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            if(((plan.sourceStages|plan.targetStages)&~valid)||
                std::any_of(uses[index].begin(),uses[index].end(),[](const auto& u){return u.stages!=VK_PIPELINE_STAGE_TRANSFER_BIT;}))
                throw std::invalid_argument("non-transfer operation on DMA queue");
            result.transfers_.push_back(std::move(plan));
        } else result.passes_.push_back(std::move(plan));
    }
    // Even a publication without a current reader must retire with the frame.
    if(!result.transfers_.empty()&&!result.waitStages_)result.waitStages_=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    return result;
}

NativeFramePlan NativeFramePlanCache::compile(const NativeFrameGraph& graph) {
    // Compare the entire declaration, never a hash or a snapshot revision.
    // Handles and callbacks are bindings, not part of the dependency graph.
    key_.clear();
    const auto put=[&](auto... v){(key_.push_back(uint64_t(v)),...);};
    const auto range=[&](const VkImageSubresourceRange& r){
        put(r.aspectMask,r.baseMipLevel,r.levelCount,r.baseArrayLayer,r.layerCount);
    };
    put(graph.images_.size(),graph.buffers_.size(),graph.pools_.size(),graph.temporaries_.size(),graph.passes_.size());
    for(const auto& img:graph.images_) {range(img.range);put(img.layout,img.stages,img.access);}
    for(const auto& buf:graph.buffers_)put(buf.size,buf.stages,buf.access,buf.initialized);
    for(auto pool:graph.pools_)put(pool.first,pool.count);
    for(auto [i,pool]:graph.temporaries_)put(i,pool);
    for(const auto& p:graph.passes_) {
        put(p.queue,p.discardable,p.images.size(),p.buffers.size(),p.after.size());
        for(auto id:p.after)put(id.value);
        for(const auto& u:p.images){put(u.image.value,u.stages,u.access,u.layout,u.finalLayout,u.mode);range(u.range);}
        for(const auto& u:p.buffers)put(u.buffer.value,u.offset,u.size,u.stages,u.access,u.mode);
    }
    for(auto& e:entries_)if(e.key==key_) {
        hit_=true;
        auto plan=e.plan;
        size_t image=0,buffer=0;
        for(auto& handle:plan.resolved_){
            const auto id=e.images[image++];
            handle=id==UINT32_MAX?VK_NULL_HANDLE:graph.images_[id].image;
        }
        const auto bind=[&](auto& passes){
            for(auto& p:passes) {
                const auto& input=graph.passes_[p.id.value];
                p.name=input.name;
                p.commands=input.commands;
                for(auto& b:p.imageBarriers)b.image=graph.images_[e.images[image++]].image;
                for(auto& b:p.bufferBarriers)b.buffer=graph.buffers_[e.buffers[buffer++]].buffer;
            }
        };
        bind(plan.transfers_);bind(plan.passes_);
        return plan;
    }
    hit_=false;
    auto plan=graph.compile();
    // Transient upload graphs with thousands of independent intervals are
    // not worth retaining. Keep cache cost bounded during scene switches.
    if(key_.size()>32768)return plan;
    // Do not deep-copy unique upload and culling declarations while moving.
    // Two recent signatures allow alternating camera graphs to warm up.
    if(key_.size()>512&&recent_[0]!=key_&&recent_[1]!=key_) {
        recent_[admission_++%recent_.size()]=key_;
        return plan;
    }
    Entry e;
    e.key=key_;
    e.plan=plan;
    std::unordered_map<VkImage,uint32_t> images;
    std::unordered_map<VkBuffer,uint32_t> buffers;
    for(uint32_t i=0;i<graph.images_.size();++i)images.emplace(graph.images_[i].image,i);
    for(uint32_t i=0;i<graph.buffers_.size();++i)buffers.emplace(graph.buffers_[i].buffer,i);
    const auto unbindImage=[&](VkImage& handle){
        if(!handle){e.images.push_back(UINT32_MAX);return;}
        e.images.push_back(images.at(handle));
        handle=VK_NULL_HANDLE;
    };
    for(auto& handle:e.plan.resolved_)unbindImage(handle);
    const auto unbind=[&](auto& passes){
        for(auto& p:passes) {
            p.commands={};
            for(auto& b:p.imageBarriers)unbindImage(b.image);
            for(auto& b:p.bufferBarriers) {
                e.buffers.push_back(buffers.at(b.buffer));
                b.buffer=VK_NULL_HANDLE;
            }
        }
    };
    unbind(e.plan.transfers_);unbind(e.plan.passes_);
    entries_[next_++%entries_.size()]=std::move(e);
    return plan;
}

NativeGraphSubmissions NativeFramePlan::submissions(VkCommandBuffer graphics,VkCommandBuffer transfer,VkSemaphore ready) const {
    if(!graphics)throw std::invalid_argument("missing graphics command buffer");
    NativeGraphSubmissions result;
    result.graphics.command(graphics);
    if(!transfers_.empty()) {
        if(!transfer||transfer==graphics||!ready)throw std::invalid_argument("missing independent DMA submission");
        result.transfer.command(transfer);
        result.transfer.signal(ready);
        result.graphics.wait(ready,waitStages_);
    }
    return result;
}

static void recordBatch(std::span<const NativeGraphPassPlan> passes_,VkCommandBuffer commands,VkQueryPool completionTimestamps,uint32_t firstQuery) {
    if(!commands)throw std::invalid_argument("frame graph requires a recording command buffer");
    for(const auto& pass:passes_) {
        if(!pass.memoryBarriers.empty()||!pass.bufferBarriers.empty()||!pass.imageBarriers.empty())
            vkCmdPipelineBarrier(commands,pass.sourceStages,pass.targetStages,0,
                static_cast<uint32_t>(pass.memoryBarriers.size()),pass.memoryBarriers.data(),
                static_cast<uint32_t>(pass.bufferBarriers.size()),pass.bufferBarriers.data(),
                static_cast<uint32_t>(pass.imageBarriers.size()),pass.imageBarriers.data());
        if(pass.commands)pass.commands(commands);
        if(completionTimestamps)
            vkCmdWriteTimestamp(commands,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,completionTimestamps,firstQuery++);
    }
}

void NativeFramePlan::recordTransfers(VkCommandBuffer cmd) const {
    recordBatch(transfers_,cmd,VK_NULL_HANDLE,0);
}

void NativeFramePlan::record(VkCommandBuffer cmd,VkQueryPool timestamps,uint32_t first) const {
    recordBatch(passes_,cmd,timestamps,first);
}

}
