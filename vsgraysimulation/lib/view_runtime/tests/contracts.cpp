#include <vsgraysim/view_runtime/ViewScheduler.h>
#include <vsgraysim/view_runtime/PageDemand.h>
#include <stdexcept>
using namespace vsgraysim::view_runtime;
void check(bool valid){if(!valid)throw std::runtime_error("view policy violation");}
int main(){
    PreviewAdmission admit;
    check(!admit.defer(false,2,true)&&!admit.defer(true,12,true));
    check(admit.defer(true,3,true)&&!admit.defer(true,3,true));
    check(admit.defer(true,3,true)&&!admit.defer(true,3,false));
    CameraDelivery stream;
    check(stream.accept(-1,-1)&&stream.accept(1,1)&&stream.accept(1,1));
    check(!stream.accept(1,4)&&stream.accept(3,4)&&!stream.accept(2,4));
    check(stream.accept(4,4)&&stream.accept(4,4));
    ViewScheduler<3> s;
    auto same=[](unsigned a,unsigned b){return a==0&&b==2;};
    auto different=[](unsigned,unsigned){return false;};
    s.request(2);
    check(s.next(7)==2);
    check(s.begin(5,4,false,same).available==1);
    check(s.begin(5,0,true,same).pair&&s.next(5)==0);
    check(s.begin(5,0,true,different).deferMs==2);
    check(!s.begin(5,0,true,different).deferMs);
    s.consumed(2);
    s.request(0);
    unsigned visited=0;
    for(int i=0;i<30;++i)visited|=1u<<s.next(7);
    check(visited==7);
    s.close(0);
    check(s.next(8)==-1&&!s.begin(7,0,true,same).pair);
    s.request(0);
    s.submitted(0);
    check(!s.eligible(6));
    s.request(2);
    check(s.next(s.eligible(6))==2);
    s.begin(7,1,false,different);
    unsigned competing=0;
    for(unsigned turn=0;turn<12;++turn)competing|=1u<<s.next(s.eligible(6));
    check(competing==6);
    s.begin(7,0,true,different);
    check(s.eligible(7)==7);
    check(s.begin(5,0,true,same).pair);
    s.submitted(2);
    check(s.eligible(1)==1);
    s.close(2);
    check(s.eligible(1)==1);
    // Shared live world. A closing high-index view must not block its
    // peers or leave a stale interaction when the slot is reused.
    ViewScheduler<6> group;
    for(unsigned i=0;i<6;++i)group.request(i);
    unsigned seen=0;
    for(unsigned i=0;i<6;++i) {
        const auto slot=group.next(63);
        check(slot>=0&&slot<6);
        seen|=1u<<slot;
        group.consumed(unsigned(slot));
    }
    check(seen==63);
    group.request(5);
    group.submitted(5);
    group.close(5);
    check(group.eligible(31)==31);
    check(group.begin(33,0,true,[](unsigned a,unsigned b){return a==0&&b==5;}).pair);
    struct Hint {int key,priority;};
    std::vector<Hint> h{{1,3},{2,1}};
    check(mergeRequests(h,{{1,4},{3,4}})==1);
    prioritize(h);
    check(h.size()==3&&h[0].priority==4&&h[0].key==1&&h[1].key==3);
    std::vector<int> pages{2,1,2};
    uniquePages(pages);
    check(pages==std::vector<int>({1,2}));
}
