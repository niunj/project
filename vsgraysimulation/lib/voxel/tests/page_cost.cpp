// A CPU data-structure benchmark. Includes temporary destruction and a
// verified delta, excludes scene loading, surface extraction and GPU work.
#include <vsgraysim/voxel/Pages.h>
#include <chrono>
#include <iostream>
#include <random>

namespace {
using namespace vsgraysim::voxel;
using Clock=std::chrono::steady_clock;
template<class F> void measure(const char* operation,F f) {
    std::mt19937 random(905);
    std::vector<double> timings;
    for(size_t i=0;i<220;++i) {
        const size_t index=random()%maxCells;
        const auto start=Clock::now();
        const size_t changed=f(index);
        const auto stop=Clock::now();
        if(changed!=index)throw std::runtime_error("unexpected edit");
        if(i>=20)timings.push_back(std::chrono::duration<double,std::micro>(stop-start).count());
    }
    std::sort(timings.begin(),timings.end());
    std::cout<<operation<<" p50_us="<<timings[99]<<" p95_us="<<timings[189]<<'\n';
}
template<class T> void run() {
    std::vector<T> dense(maxCells,T(1));
    const auto field=Pages<T>::fromDense(dense);
    std::cout<<"cells="<<maxCells<<" pages="<<field.residentPages()<<" payload_bytes="<<field.payloadBytes<<'\n';
    measure("dense_copy_edit",[&](size_t index){
        auto next=dense;
        next[index]=0;
        return next[index]?maxCells:index;
    });
    measure("page_copy_edit",[&](size_t index){
        auto next=field;
        next.set(index,0);
        return next[index]?maxCells:index;
    });
    measure("page_copy_edit_and_diff",[&](size_t index){
        auto next=field;
        next.set(index,0);
        size_t changed=maxCells;
        next.visitChanges(field,[&](size_t cell){changed=cell;});
        return changed;
    });
}
}
int main() {run<bool>();run<uint16_t>();}
