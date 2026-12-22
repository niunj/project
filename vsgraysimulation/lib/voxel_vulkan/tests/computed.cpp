#include "GpuComputedResourcePool.h"
#include "GpuPassQuality.h"
#include <future>
#include <iostream>
using namespace vsgraysim::render;
namespace {
struct Texture {uint64_t bytes=8;};
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
}
int main() try {
    {
        using Q=GpuPassQuality;
        Q quality;
        const Q::Values cost{18,5,1,.3f,.2f},coverage{1,.2f,.5f,.1f,.05f};
        for(int i=0;i<12;++i)quality.retire(quality.select(33,2,false),29,cost,coverage);
        auto a=quality.select(33,2,false);
        check(!a.tier[Q::Ground]&&a.tier[Q::Clouds]==2&&a.tier[Q::Ocean]==2,"independent pass promotions");
        check(!a.tier[Q::Lighting],"promoted a cold solar refresh on a warm-cache margin");
        auto none=coverage;
        none[Q::Ocean]=0;
        quality.retire(a,29,cost,none);
        check(!quality.select(33,2,false).tier[Q::Ocean],"absent water retained budget");
        quality.retire(quality.select(33,2,false),60,cost,coverage);
        check(!quality.select(33,2,false).tier[Q::Clouds],"overload protection");
        check(!quality.select(33,2,true).active,"pressure retained adaptive mode");
        quality.retire(a,15,cost,coverage);
        check(!quality.select(0,2,false).active,"reference quality modified");
        const auto stale=quality.select(40,2,false);
        const auto fresh=quality.select(30,1,false);
        for(int i=0;i<20;++i)quality.retire(stale,10,cost,coverage);
        check(quality.select(30,1,false).allowance==fresh.allowance,"obsolete feedback changed a new deadline");
        for(int i=0;i<20;++i)quality.retire(quality.select(30,1,false),25,cost,coverage);
        check(quality.select(30,1,false).tier[Q::Clouds]==1,"normal view exceeded tier ceiling");
        auto invalid=cost;
        invalid[0]=-1;
        const auto valid=quality.select(30,1,false);
        quality.retire(valid,90,invalid,coverage);
        check(quality.select(30,1,false).tier==valid.tier,"invalid timing changed a live plan");
        check(!quality.select(30,0,false).active,"preview consumed quality budget");
    }
    {
        GpuComputedResourcePool shared(16);
        unsigned allocations=0;
        auto create=[&]{++allocations;return std::make_unique<Texture>();};
        {auto page=shared.acquire<Texture>({"shared"},"texture",create,1,false);page.submitted();}
        {auto page=shared.acquire<Texture>({"private"},"texture",create,1);page.submitted();}
        check(allocations==2&&!shared.stats().recycles,"recycled an external immutable allocation");
    }
    {
        constexpr auto MiB=1ull<<20;
        auto high=GpuQualityPlan::select(512*MiB,128*MiB,64*MiB,2,false,2,1920*1080,200);
        auto low=GpuQualityPlan::select(512*MiB,128*MiB,64*MiB,2,false,0,1920*1080,200);
        auto tight=GpuQualityPlan::select(512*MiB,128*MiB,64*MiB,2,true,2,1920*1080,200);
        check(high.deviceBytes==low.deviceBytes&&high.replicaBytes&&!low.replicaBytes&&
              !tight.replicaBytes&&tight.weatherVersions==1,"per-view quality budget");
        check(high.overlaySlots>1024&&low.overlaySlots==256&&!tight.overlaySlots,"overlay budget");
        GpuAdaptiveQuality control;
        auto sample=[&](double ms){control.complete(control.select(30,2,false),ms);};
        auto stale=control.select(30,2,false);
        for(int i=0;i<6;++i)sample(15);
        control.complete(stale,100);
        check(control.select(30,2,false).tier==1,"stale completion changed quality");
        for(int i=0;i<6;++i)sample(15);
        sample(34);
        check(control.select(30,2,false).tier==2,"single spike changed quality");
        sample(34);
        check(control.select(30,2,false).tier==1,"persistent overload");
        for(int i=0;i<20;++i)sample(8);
        check(control.select(30,2,false).tier==1,"premature retry");
        sample(49);
        check(!control.select(30,2,false).tier,"severe overload");
        for(int i=0;i<20;++i)control.complete(control.select(30,1,false),8);
        check(control.select(30,1,false).tier==1,"normal ceiling");
        check(!control.select(30,1,true).tier&&!control.select(0,2,false).tier&&
              !control.select(30,0,false).tier,"reference and pressure");
        using Layer=GpuQualityPlan::Layer;
        GpuComputedResourcePool tiers(24);
        auto add=[&](const char* name,Layer layer,uint8_t priority){
            auto page=tiers.acquire<Texture>({name},name,[]{return std::make_unique<Texture>();},1,true,layer,priority);
            page.prepared();
            check(!page.needsCompute(),"duplicate computation");
            page.submitted();
        };
        add("air",Layer::Atmosphere,1);add("key",Layer::Lighting,2);add("preview",Layer::Lighting,0);
        tiers.setBudget(16);
        check(tiers.contains({"air"})&&tiers.contains({"key"})&&!tiers.contains({"preview"}),"cache tier");
        tiers.setBudget(8);
        check(tiers.contains({"air"}),"atmosphere should outlive transient probes");
    }
    GpuComputedResourcePool cache(24);
    auto acquire=[&](std::string name){
        return cache.acquire<Texture>({std::move(name)},"texture",[]{return std::make_unique<Texture>();});
    };
    {
        auto pending=acquire("A");
        try {
            auto invalid=pending.retain();
            check(false,"unpublished history retained");
        } catch(const std::logic_error&) {}
        auto duplicate=acquire("A");
        check(duplicate.needsCompute()&& &duplicate.get<Texture>()!=&pending.get<Texture>(),"read before submission");
    }
    check(cache.stats().aborted==1&&!cache.stats().resident,"rollback failed");
    auto writer=acquire("A");
    auto waiter=std::async(std::launch::async,[&]{return acquire("A");});
    writer.submitted();
    auto reader=waiter.get();
    check(!reader.needsCompute()&& &writer.get<Texture>()==&reader.get<Texture>(),"published result not shared");
    try {
        auto bad=cache.acquire<Texture>({"A"},"other",[]{return std::make_unique<Texture>();});
        check(false,"layout mismatch accepted");
    }catch(const std::invalid_argument&){}
    for(auto id:{"B","C","D"}){auto product=acquire(id);product.submitted();}
    check(cache.stats().recycles==1&&cache.stats().resident==24&&!acquire("A").needsCompute(),"in-flight image recycled");
    cache.setBudget(8);
    check(cache.stats().resident==8&&cache.stats().evictions==2,"eviction failed");
    auto transient=acquire("large");transient.submitted();
    check(acquire("large").needsCompute(),"over-budget result cached");
    auto history=reader.retain();
    writer={};reader={};cache.setBudget(0);
    check(cache.stats().resident==8&&history.get<Texture>().bytes==8,"history allocation recycled early");
    history={};cache.setBudget(0);
    check(!cache.stats().resident,"budget did not release idle textures");
    cache.setBudget(24);
    try {
        cache.acquire<Texture>({"retry"},"texture",[]()->std::unique_ptr<Texture>{throw std::bad_alloc();});
        check(false,"allocator failure swallowed");
    } catch(const std::bad_alloc&){}
    auto retried=acquire("retry");retried.submitted();
    check(!acquire("retry").needsCompute(),"failed reservation leaked");
    cache.retireFrame(0);
    check(cache.stats().resident==8,"expired pinned computation");
    retried={};
    cache.retireFrame(1);
    check(cache.stats().resident==8,"early idle eviction");
    cache.retireFrame(1);
    check(!cache.stats().resident,"stale result retained");
    unsigned imports=0;
    for(auto key:{"first","second","third"}){
        auto product=cache.acquire<Texture>({key},"direct",[&]{
            ++imports;
            return std::make_unique<Texture>();
        },1,false);
        product.submitted();
    }
    check(imports==3&&cache.stats().resident==8&&!cache.contains({"first"})&&cache.contains({"third"}),
          "external storage recycled or version ring not bounded");
    std::cout<<"computed resource ownership OK\n";
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
