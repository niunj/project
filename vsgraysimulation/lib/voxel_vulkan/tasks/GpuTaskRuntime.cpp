#include "GpuTaskRuntime.h"
#include "VoxelDeviceContext.h"
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

namespace vsgraysim::gpu_tasks {
std::vector<Strip> splitRows(uint32_t height,uint32_t parts,uint32_t alignment){
    if(!height||!parts||!alignment)throw std::invalid_argument("empty GPU partition");
    const uint64_t groups=1+(height-1)/alignment;
    parts=std::min<uint64_t>(groups,parts);
    std::vector<Strip> result;
    uint32_t start=0;
    for(uint64_t i=1;i<=parts;++i){
        uint32_t end=std::min<uint64_t>(height,groups*i/parts*alignment);
        result.push_back({start,end-start});
        start=end;
    }
    return result;
}
std::vector<Step> schedule(std::span<const Task> jobs,uint32_t count){
    const auto n=jobs.size();
    if(!count||count>8||!n||n>4096)throw std::invalid_argument("invalid GPU graph size");
    std::vector<std::vector<uint32_t>> dependencies(n);
    for(uint32_t i=0;i<n;++i){
        auto& job=jobs[i];
        if(!job.record||!job.cost||job.cost>UINT64_MAX/n||job.lane<-1||job.lane>=int(count))
            throw std::invalid_argument("invalid GPU task");
        auto& deps=dependencies[i];
        deps=job.after;
        for(auto v:deps)if(v>=n||v==i)throw std::invalid_argument("invalid GPU dependency");
        for(auto a:job.access){
            if(!a.resource||a.begin>=a.end)throw std::invalid_argument("invalid GPU interval");
            for(uint32_t j=0;j<i;++j)
                for(auto b:jobs[j].access)
                    if(a.resource==b.resource&&(a.write||b.write)&&a.begin<b.end&&b.begin<a.end){
                        deps.push_back(j);break;
                    }
        }
        std::sort(deps.begin(),deps.end());
        deps.erase(std::unique(deps.begin(),deps.end()),deps.end());
    }
    std::vector<Step> steps;
    std::vector<uint64_t> finish(n),load(count);
    // Dependency-ready longest jobs first, with explicit priority overrides.
    std::vector<unsigned> degree(n);
    std::vector<std::vector<uint32_t>> next(n);
    std::vector<uint32_t> ready;
    for(uint32_t i=0;i<n;++i){
        degree[i]=dependencies[i].size();
        if(!degree[i])ready.push_back(i);
        for(auto d:dependencies[i])next[d].push_back(i);
    }
    while(!ready.empty()){
        auto it=std::max_element(ready.begin(),ready.end(),[&](auto a,auto b){
            return std::tie(jobs[a].priority,jobs[a].cost)<std::tie(jobs[b].priority,jobs[b].cost);
        });
        auto i=*it;
        ready.erase(it);
        auto q=jobs[i].lane<0?uint32_t(std::min_element(load.begin(),load.end())-load.begin()):uint32_t(jobs[i].lane);
        for(auto d:dependencies[i])load[q]=std::max(load[q],finish[d]);
        finish[i]=load[q]+=jobs[i].cost;
        steps.push_back({i,q,std::move(dependencies[i])});
        for(auto j:next[i])if(!--degree[j])ready.push_back(j);
    }
    if(steps.size()!=n)throw std::invalid_argument("cyclic GPU graph");
    return steps;
}
namespace {
void check(VkResult r){
    if(r!=VK_SUCCESS)throw std::runtime_error("GPU task submission failed "+std::to_string(r));
}
using Values=std::array<uint64_t,8>;
}
struct TaskRuntime::State {
    std::shared_ptr<render::VoxelDeviceContext> host;
    VkDevice device{};
    VkCommandPool pool{};
    VkFence done{};
    std::vector<VkCommandBuffer> commands;
    std::array<VkSemaphore,8> signals{};
    Values serial{};
    uint32_t count=1;
    bool pending=false;
    ~State(){
        if(!device)return;
        if(pending)vkWaitForFences(device,1,&done,VK_TRUE,UINT64_MAX);
        for(auto signal:signals)if(signal)vkDestroySemaphore(device,signal,nullptr);
        if(done)vkDestroyFence(device,done,nullptr);
        if(pool)vkDestroyCommandPool(device,pool,nullptr);
    }
    void send(uint32_t lane,const Values& waits,VkCommandBuffer cmd,bool last){
        Values values{};
        std::array<VkSemaphore,8> wait{};
        std::array<VkPipelineStageFlags,8> stages{};
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        for(uint32_t q=0;q<count;++q)if(waits[q]){
            auto i=info.waitSemaphoreCount++;
            wait[i]=signals[q];values[i]=waits[q];stages[i]=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        }
        info.pWaitSemaphores=wait.data();info.pWaitDstStageMask=stages.data();
        info.commandBufferCount=cmd?1:0;info.pCommandBuffers=&cmd;
        VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        info.pNext=&timeline;
        timeline.waitSemaphoreValueCount=info.waitSemaphoreCount;
        timeline.pWaitSemaphoreValues=values.data();
        info.signalSemaphoreCount=timeline.signalSemaphoreValueCount=1;
        info.pSignalSemaphores=&signals[lane];
        ++serial[lane];
        timeline.pSignalSemaphoreValues=&serial[lane];
        check(host->submitLane(lane,info,last?done:VK_NULL_HANDLE));
    }
};
TaskRuntime::TaskRuntime(std::shared_ptr<render::VoxelDeviceContext> host):state(std::make_unique<State>()){
    if(!host)throw std::invalid_argument("missing GPU context");
    auto& s=*state;
    s.host=host;s.device=host->vk();
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex=host->sceneDevice()->adapter.graphics;
    pool.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    check(vkCreateCommandPool(s.device,&pool,nullptr,&s.pool));
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    check(vkCreateFence(s.device,&fence,nullptr,&s.done));
    if(host->indexing.timelineSemaphore)s.count=host->queueCount();
    if(s.count>1){
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,nullptr,VK_SEMAPHORE_TYPE_TIMELINE,0};
        VkSemaphoreCreateInfo ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,&type};
        for(uint32_t i=0;i<s.count;++i)check(vkCreateSemaphore(s.device,&ci,nullptr,&s.signals[i]));
    }
}
TaskRuntime::~TaskRuntime()=default;
uint32_t TaskRuntime::lanes() const{return state->count;}
bool TaskRuntime::wait(uint64_t ns){
    auto& s=*state;
    if(!s.pending)return true;
    auto status=vkWaitForFences(s.device,1,&s.done,VK_TRUE,ns);
    if(status==VK_TIMEOUT)return false;
    check(status);
    s.pending=false;
    return true;
}
TaskRuntime::Stats TaskRuntime::enqueue(std::span<const Task> jobs,VkCommandBuffer copy){
    auto& s=*state;
    if(s.pending)throw std::logic_error("GPU arena in flight");
    auto plan=schedule(jobs,s.count);
    Stats stats{uint32_t(plan.size())};
    check(vkResetCommandPool(s.device,s.pool,0));
    // A chain cannot overlap. Fuse it into one submission including readback.
    bool parallel=std::any_of(jobs.begin(),jobs.end(),[](auto& t){return t.lane>0;});
    for(size_t i=1;s.count>1&&!parallel&&i<plan.size();++i){
        auto& deps=plan[i].dependencies;
        parallel=!std::binary_search(deps.begin(),deps.end(),plan[i-1].task);
    }
    const auto required=parallel?plan.size():1;
    if(s.commands.size()<required){
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool=s.pool;
        alloc.commandBufferCount=uint32_t(required-s.commands.size());
        alloc.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        std::vector<VkCommandBuffer> added(alloc.commandBufferCount);
        check(vkAllocateCommandBuffers(s.device,&alloc,added.data()));
        s.commands.insert(s.commands.end(),added.begin(),added.end());
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,nullptr,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    for(size_t i=0;i<required;++i){
        auto cmd=s.commands[i];
        check(vkBeginCommandBuffer(cmd,&begin));
        if(parallel)jobs[plan[i].task].record(cmd);
        else for(auto& step:plan){
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_MEMORY_WRITE_BIT,
                VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT};
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,1,&barrier,0,nullptr,0,nullptr);
            jobs[step.task].record(cmd);
        }
        check(vkEndCommandBuffer(cmd));
    }
    check(vkResetFences(s.device,1,&s.done));
    if(!parallel){
        VkCommandBuffer commands[]{s.commands[0],copy};
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount=copy?2:1;info.pCommandBuffers=commands;
        check(s.host->submit(info,s.done));
        stats.activeQueues=stats.submissions=1;
    }else{
        std::vector<std::pair<uint32_t,uint64_t>> points(jobs.size());
        Values last{};
        // Record everything before the first submit. A failed recorder cannot
        // strand another queue on an unsignalled timeline point.
        try {
            uint64_t entry=0;
            if(plan.front().lane!=0||std::any_of(plan.begin()+1,plan.end(),
                [](auto& step){return step.dependencies.empty();})){
                s.send(0,{}, {},false);
                entry=s.serial[0];
                ++stats.submissions;
            }
            for(size_t i=0;i<plan.size();++i){
                auto& step=plan[i];
                Values waits{};
                waits[0]=entry;
                for(auto d:step.dependencies){
                    auto [q,value]=points[d];
                    waits[q]=std::max(waits[q],value);
                }
                const auto q=step.lane;
                s.send(q,waits,s.commands[i],false);
                if(!i&&!entry)entry=s.serial[0];
                if(!last[q])++stats.activeQueues;
                last[q]=s.serial[q];
                points[step.task]={q,last[q]};
                ++stats.submissions;
            }
            s.send(0,last,copy,true);
            ++stats.submissions;
        }catch(...){
            s.host->waitIdle();
            throw;
        }
    }
    s.pending=true;
    return stats;
}
}
