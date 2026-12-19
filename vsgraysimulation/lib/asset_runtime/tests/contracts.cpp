#include <vsgraysim/asset_runtime/File.h>
#include <vsgraysim/asset_runtime/Budget.h>
#include <atomic>
#include <fstream>
#include <iostream>

namespace {
using namespace vsgraysim::asset;
namespace fs=std::filesystem;
void check(bool value,const char* reason) {if(!value)throw std::runtime_error(reason);}
template<class F> void rejects(F fn) {
    try {fn();}catch(const std::exception&){return;}
    throw std::runtime_error("invalid operation accepted");
}
Key key(uint64_t chunk) {return {Kind::Voxel,"test","v1","density",chunk};}
auto number(int n) {return [n]{return std::make_shared<int>(n);};}
size_t size(int){return sizeof(int);}

void singleFlight() {
    std::atomic<int> calls{0};
    std::promise<void> entered,release;
    Cache cache({128,4,1,1});
    auto pending=cache.request<int>(key(0),[&,wait=release.get_future().share()]() mutable {
        ++calls;
        entered.set_value();
        wait.wait_for(std::chrono::seconds(5));
        return number(42)();
    },size);
    entered.get_future().wait();
    auto joined=cache.request<int>(key(0),number(99),size);
    auto queued=cache.request<int>(key(1),number(1),size,Priority::Prefetch);
    auto rejected=cache.request<int>(key(2),number(2),size);
    const bool waiting=!pending.ready()&&!joined.ready()&&cache.stats().pending==2;
    cache.invalidate(Kind::Voxel,"test");
    auto replacement=cache.load<int>(key(0),number(10),size);
    release.set_value();
    check(waiting&&queued.valid()&&!rejected.valid(),"queue limits");
    check(*queued.get()==1&&pending.get()==joined.get()&&*joined.get()==42&&calls==1,"shared result");
    check(cache.load<int>(key(0),number(-1),size)==replacement,"stale completion overwrote new generation");
    auto s=cache.stats();
    check(s.joined==1&&s.rejected==1&&s.pending==0&&s.entries==1,"admission accounting");
}

void retention() {
    Cache cache({2*sizeof(int),2,2,1});
    auto read=[&](int n){return cache.load<int>(key(n),number(n),size);};
    auto a=read(1),b=read(2);
    check(read(1)==a,"cache hit");
    read(3);
    check(cache.stats().evicted==1&&read(1)==a&&read(2)!=b&&*b==2,"LRU and pin");
    rejects([&]{cache.load<double>(key(2),[]{return std::make_shared<double>();},[](double){return 8;});});
    auto big=cache.load<int>(key(4),number(4),[](int){return size_t(-1);});
    check(*big==4&&cache.stats().bypassed==1&&cache.stats().peakBytes==2*sizeof(int),"oversize admission");
    auto fail=cache.request<int>(key(5),[]{return std::shared_ptr<int>();},size);
    rejects([&]{fail.get();});
    check(*read(5)==5&&cache.stats().failed==1,"retry");
    rejects([&]{cache.load<int>(key(6),[&]{return read(6);},size);});
    cache.trim(0);
    check(cache.stats().bytes==0&&cache.stats().entries==0&&*a==1,"trim");
    auto other=key(1);
    read(1);
    other.version="v2";
    check(*cache.load<int>(other,number(7),size)==7,"generation");
    other.kind=Kind::Model;
    check(*cache.load<int>(other,number(8),size)==8,"kind");
    other.variant="normals";
    check(*cache.load<int>(other,number(9),size)==9,"decode variant");
    Ticket<int> retained;
    {
        Cache shortLived;
        retained=shortLived.request<int>(key(4),number(4),size);
    }
    check(retained.ready()&&*retained.get()==4,"shutdown drain");
}

void chunks() {
    struct Temp {
        fs::path dir=fs::temp_directory_path()/("p2-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        Temp(){check(fs::create_directory(dir),"temporary directory");}
        ~Temp(){std::error_code ec;fs::remove_all(dir,ec);}
    } tmp;
    auto path=tmp.dir/"stream";
    std::ofstream(path,std::ios::binary)<<"abcdefghi";
    Cache cache;
    File old(path);
    rejects([&]{ChunkReader bad(cache,old,Kind::Terrain,8);});
    auto read=[&]{
        ChunkReader reader(cache,File(path),Kind::Terrain,9,4);
        std::string data(9,' ');
        reader.read(data.data(),3);
        reader.read(data.data()+3,6);
        reader.verify();
        rejects([&]{reader.read(data.data(),1);});
        return data;
    };
    check(read()=="abcdefghi"&&read()=="abcdefghi"&&cache.stats().hits==3,"chunk reuse");
    std::ofstream(tmp.dir/"replacement",std::ios::binary)<<"012345678";
    fs::last_write_time(tmp.dir/"replacement",fs::last_write_time(path)+std::chrono::seconds(2));
    fs::rename(tmp.dir/"replacement",path);
    rejects([&]{old.verify();});
    check(read()=="012345678","stale file data");
}
}
int main() try {
    singleFlight();
    retention();
    chunks();
    SceneBudget b;
    for(size_t i=0;i<b.roots;++i)b.add(false);
    rejects([&]{b.add(false);});
    for(size_t i=0;i<b.fragments;++i)b.add(true);
    rejects([&]{b.add(true);});
    check(!b.availableFragments(),"fragment capacity");
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
