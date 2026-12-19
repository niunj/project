#include <vsgraysim/view_runtime/ViewScheduler.h>
#include <vsgraysim/view_runtime/PageDemand.h>
#include <stdexcept>
using namespace vsgraysim::view_runtime;
void check(bool valid){if(!valid)throw std::runtime_error("view policy violation");}
int main(){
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
    struct Hint {int key,priority;};
    std::vector<Hint> h{{1,3},{2,1}};
    check(mergeRequests(h,{{1,4},{3,4}})==1);
    prioritize(h);
    check(h.size()==3&&h[0].priority==4&&h[0].key==1&&h[1].key==3);
    std::vector<int> pages{2,1,2};
    uniquePages(pages);
    check(pages==std::vector<int>({1,2}));
}
