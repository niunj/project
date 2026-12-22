#include "GpuComputedResourcePool.h"
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace vsgraysim::render;
namespace {
void check(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
struct Page {uint64_t bytes=8;};
}
int main()try{
    const auto id="deadbeef-"+std::to_string(getpid());
    const auto path="/dev/shm/voxel-compute-v1-"+std::to_string(geteuid())+"-"+id;
    int ready[2];
    check(!pipe(ready),"pipe");
    auto ledger=std::make_shared<GpuCacheLedger>(id,24);
    ledger->publishBytes(100);
    auto child=fork();
    check(child>=0,"fork");
    if(child==0){
        close(ready[0]);
        GpuCacheLedger peer(id,48);
        peer.publishBytes(200);
        auto reserved=peer.reserve(16);
        if(peer.limit()!=24||!reserved||peer.clients()!=2||write(ready[1],"x",1)!=1)_exit(2);
        alarm(10);
        pause();
        _exit(3);
    }
    close(ready[1]);
    char signal;
    check(read(ready[0],&signal,1)==1&&ledger->clients()==2,"peer not counted");
    close(ready[0]);
    check(ledger->residentBytes()==316,"wrong cross-process slab + image total");
    GpuComputedResourcePool pool(64);
    pool.attachLedger(ledger);
    auto acquire=[&](const char* key){
        return pool.acquire<Page>({key},"8",[]{return std::make_unique<Page>();});
    };
    auto writer=acquire("one");
    auto identity=writer.identity();
    check(!pool.pin({"one"},identity),"unsubmitted image exported");
    writer.submitted();
    auto external=pool.pin({"one"},identity);
    writer={};
    auto fallback=acquire("two");
    fallback.submitted();
    check(external&&pool.stats().resident==8&&pool.stats().bypasses==1,"global budget exceeded");
    check(!kill(child,SIGKILL)&&waitpid(child,nullptr,0)==child,"child cleanup");
    check(ledger->residentBytes()==108,"crashed worker charged against residency");
    check(ledger->clients()==1&&ledger->reserve(16)&&!ledger->reserve(17),"crash leaked credit");
    pool.setBudget(0);
    check(!ledger->reserve(24),"lost a live external lease");
    external={};pool.setBudget(0);
    check(ledger->reserve(24)&&!pool.pin({"one"},identity),"stale export");
    int image=ledger->reserveFd(12);
    int imported=dup(image);
    close(image);
    check(imported>=0&&ledger->residentBytes()==112,"image credit lost at export");
    close(imported);
    check(ledger->residentBytes()==100,"image credit leaked after import");
    unlink(path.c_str());
    std::cout<<"Global reservations, publication, pins and crash recovery OK\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
