#include <vsgraysim/render/NativeFrameGraph.h>
#include <array>
#include <memory>
#include <iostream>
#include <stdexcept>
using namespace vsgraysim::render;
namespace {
using A=NativeGraphAccess;
constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
template<class F> void rejects(F fn) {
    try {fn();} catch(const std::logic_error&){return;}
    throw std::runtime_error("invalid frame graph accepted");
}
NativeGraphImageUse image(NativeGraphImageId id,A mode) {
    return {id,{},compute,mode==A::Read?VK_ACCESS_SHADER_READ_BIT:VK_ACCESS_SHADER_WRITE_BIT,
        VK_IMAGE_LAYOUT_GENERAL,mode};
}
void products() {
    NativeFrameGraph graph;
    int count=0;
    auto build=[&](NativeGraphImageId id){
        ++count;
        return NativeGraphPass{"spectrum",{image(id,A::Write)},{},{},[](VkCommandBuffer){},true};
    };
    NativeGraphImage field{(VkImage)uintptr_t(55),{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    auto id=graph.computedImage({"spectrum"},field,build);
    auto other=graph.computedImage({"spectrum"},field,build);
    auto plan=graph.compile();
    check(count==1&&id.value==other.value&&plan.passes().size()==2,"duplicate compute");
    check(plan.passes()[1].imageBarriers.at(0).newLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          "missing publication barrier");
    rejects([&]{graph.addPass({"overwrite",{image(other,A::Write)}});});
    field.image=(VkImage)uintptr_t(56);
    rejects([&]{graph.computedImage({"spectrum"},field,build);});
    NativeFrameGraph cached;
    rejects([&]{cached.computedImage({"spectrum"},field,{});});
    field.layout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    field.stages=compute;
    field.access=VK_ACCESS_SHADER_READ_BIT;
    auto hit=cached.computedImage({"spectrum"},field,build);
    cached.addPass({"reflection",{{hit,{},compute,VK_ACCESS_SHADER_READ_BIT,field.layout}}});
    check(count==1&&cached.compile().passes().size()==1,"resident resource recomputed");
}
void scratch() {
    NativeFrameGraph g;
    const std::array images{NativeGraphImage{(VkImage)uintptr_t(1),{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}}};
    const auto pool=g.transientPool(images);
    const auto a=g.transientImage(pool),b=g.transientImage(pool),dead=g.transientImage(pool);
    g.addPass({"first",{image(a,A::Write)}});
    g.addPass({"unused",{image(dead,A::Write)},{},{},{},true});
    g.addPass({"consume",{image(a,A::Read)}});
    g.addPass({"replace",{image(b,A::Write)}});
    auto p=g.compile();
    check(p.culledPasses()==1&&p.reusedImages()==1&&!p.physicalImage(dead),"lifetime and pruning");
    check(p.physicalImage(a)==images[0].image&&p.physicalImage(b)==images[0].image,"alias assignment");
    const auto& last=p.passes().back();
    check(last.dependencies.size()==1&&last.dependencies[0].value==2&&last.imageBarriers.size()==1&&
        (last.imageBarriers[0].srcAccessMask&VK_ACCESS_SHADER_READ_BIT),"missing physical WAR");
    g.addPass({"overlap",{image(a,A::Read)}});
    rejects([&]{g.compile();});
    NativeFrameGraph bad;
    auto uninitialized=bad.transientImage(bad.transientPool(images));
    bad.addPass({"bad read",{image(uninitialized,A::Read)}});
    rejects([&]{bad.compile();});
}
void cachedPlan() {
    NativeFramePlanCache cache;
    std::weak_ptr<int> old;
    int called=0;
    for(unsigned i=1;i<=3;++i) {
        NativeFrameGraph g;
        auto token=std::make_shared<int>(i);
        if(i==1)old=token;
        auto buf=(VkBuffer)uintptr_t(20+i);
        auto img=(VkImage)uintptr_t(30+i);
        const std::array pool{NativeGraphImage{img,{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}}};
        auto id=g.transientImage(g.transientPool(pool));
        auto b=g.importBuffer({buf,1024});
        g.addPass({"write",{image(id,A::Write)},{{b,0,128,compute,VK_ACCESS_SHADER_WRITE_BIT,A::Write}}});
        g.addPass({std::to_string(i),{image(id,A::Read)},{{b,i==3?64u:0u,64,compute,VK_ACCESS_SHADER_READ_BIT,A::Read}},
            {},[&,token](VkCommandBuffer){called=*token;}});
        auto plan=cache.compile(g);
        check(cache.hit()==(i==2),"incorrect plan reuse");
        auto& pass=plan.passes()[1];
        pass.commands({});
        check(called==int(i)&&pass.name==std::to_string(i),"cached callback or name");
        check(plan.physicalImage(id)==img&&pass.imageBarriers.at(0).image==img&&
            pass.bufferBarriers.at(0).buffer==buf,"cached physical resource");
        if(i>1)check(old.expired(),"cache retained recording closure");
    }
}
void visibility() {
    NativeFrameGraph g;
    auto id=g.importImage({(VkImage)uintptr_t(1),{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}});
    for(auto mode:{A::Write,A::Read,A::Read,A::Write,A::Read})
        g.addPass({"use",{image(id,mode)}});
    auto p=g.compile();
    check(p.passes()[1].imageBarriers.size()==1&&p.passes()[2].imageBarriers.empty()&&
          p.passes()[3].imageBarriers.size()==1&&p.passes()[4].imageBarriers.size()==1,"reader visibility");
    NativeFrameGraph hidden;
    std::array storage{NativeGraphImage{(VkImage)uintptr_t(2),{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}}};
    hidden.transientPool(storage);
    hidden.addPass({"invalid",{image({0},A::Write)}});
    rejects([&]{hidden.compile();});
}
void overlappingScratch() {
    NativeFrameGraph g;
    const std::array storage{
        NativeGraphImage{(VkImage)uintptr_t(1),{VK_IMAGE_ASPECT_COLOR_BIT,0,2,0,1}},
        NativeGraphImage{(VkImage)uintptr_t(2),{VK_IMAGE_ASPECT_COLOR_BIT,0,2,0,1}}};
    auto pool=g.transientPool(storage);
    auto a=g.transientImage(pool),b=g.transientImage(pool),c=g.transientImage(pool);
    g.addPass({"build",{image(a,A::Write)}});
    g.addPass({"filter",{image(a,A::Read),image(b,A::Write)}});
    g.addPass({"composite",{image(b,A::Read),image(c,A::Write)}});
    auto plan=g.compile();
    check(plan.physicalImage(a)!=plan.physicalImage(b)&&plan.physicalImage(c)==plan.physicalImage(a),
          "same-pass attachments overlap");
    NativeFrameGraph bad;
    auto tmp=bad.transientImage(bad.transientPool(storage));
    bad.addPass({"DMA",{{tmp,{},VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,A::Write}},{},{},{},false,NativeGraphQueue::Transfer});
    rejects([&]{bad.compile();});
}

void transfer() {
    NativeFrameGraph g;
    auto b=g.importBuffer({(VkBuffer)uintptr_t(1),256,0,0,false});
    g.addPass({"upload",{},{ {b,0,128,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,A::Write}},
        {},{},false,NativeGraphQueue::Transfer});
    g.addPass({"shadow",{},{ {b,0,64,compute,VK_ACCESS_SHADER_READ_BIT,A::Read},
        {b,64,64,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,A::Read}}});
    const auto p=g.compile();
    const auto cmd=(VkCommandBuffer)uintptr_t(1),dma=(VkCommandBuffer)uintptr_t(2);
    const auto semaphore=(VkSemaphore)uintptr_t(3);
    auto pair=p.submissions(cmd,dma,semaphore);
    auto x=pair.transfer.arguments(),y=pair.graphics.arguments();
    check(x.signalSemaphoreCount==1&&x.pSignalSemaphores[0]==semaphore&&y.waitSemaphoreCount==1&&
          y.pWaitSemaphores[0]==semaphore&&*y.pWaitDstStageMask==(compute|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT),"wrong queue edge");
    check(p.passes().front().dependencies.size()==1,"duplicate dependency");
    rejects([&]{p.submissions(cmd,dma,VK_NULL_HANDLE);});
    g.addPass({"uninitialized tail",{},{{b,128,128,compute,VK_ACCESS_SHADER_READ_BIT,A::Read}}});
    rejects([&]{g.compile();});
    NativeFrameGraph back;
    auto first=back.addPass({"graphics"});
    back.addPass({"late DMA",{},{},{first},{},false,NativeGraphQueue::Transfer});
    rejects([&]{back.compile();});
    NativeFrameGraph cycle;
    cycle.addPass({"a",{},{},{{1}}});cycle.addPass({"b",{},{},{{0}}});
    rejects([&]{cycle.compile();});
}
}
int main() try {products();cachedPlan();scratch();overlappingScratch();visibility();transfer();return 0;}
catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
