#include <vsgraysim/voxel/Changes.h>
#include <map>
#include <vsgraysim/voxel/Snapshot.h>

#include <glm/geometric.hpp>
#include <iostream>
#include <random>
#include <thread>

namespace {
using namespace vsgraysim::voxel;
void check(bool condition,const char* message) {
    if(!condition) throw std::runtime_error(message);
}
template<class E,class F> void rejects(F f) {
    try { f(); } catch(const E&) { return; }
    throw std::runtime_error("accepted invalid operation");
}
template<class T> void pageContract() {
    using Field=Pages<T>;
    constexpr size_t n=65539, width=Field::pageCells;
    Field field(n);
    check(!field.count()&&!field.residentPages(),"sparse allocation");
    field.fill(0,width,T(1));
    field.set(width,T(1));
    const auto first=field;
    field.fill(0,width,T(1));
    check(field.sharesPage(first,0),"equal write detached page");
    field.set(width,false);
    check(field.residentPages()==1&&first.residentPages()==2&&first[width],"page release");
    field.fill(0,width,T{});
    check(!field.count()&&!field.residentPages(),"full page clear");
    std::vector<T> dense(n);
    std::mt19937 random(481);
    for(int k=0;k<32;++k) {
        const auto old=field;
        const auto before=dense;
        for(int j=0;j<22;++j) {
            const size_t start=random()%n;
            size_t length=std::min(n-start,size_t(random()%(2*width+1)));
            T value=random()%3==0?T{}:T(random());
            if(j%2) {field.set(start,value);length=1;}
            else field.fill(start,length,value);
            std::fill_n(dense.begin()+start,length,value);
        }
        std::vector<size_t> changed,expected,occupied;
        size_t count=0;
        for(size_t i=0;i<n;++i) {
            check(old[i]==before[i]&&field.at(i)==dense[i],"copy-on-write corrupted data");
            if(before[i]!=dense[i])expected.push_back(i);
            if(dense[i])++count;
        }
        field.visitChanges(old,[&](size_t i){changed.push_back(i);});
        check(changed==expected&&field.count()==count,"change mask or count");
        field.visitChanges(Field::fromDense(dense),[](size_t){check(false,"equal pages differ");});
        Field restored(n);
        size_t end=0;
        T previous{};
        field.visitRuns([&](size_t start,size_t length,T value){
            check(value&&length&&start>=end&&(start!=end||value!=previous),"noncanonical run");
            restored.fill(start,length,value);
            end=start+length;
            previous=value;
        });
        restored.visitChanges(field,[](size_t){check(false,"run round trip");});
        if constexpr(std::is_same_v<T,bool>) {
            field.visitOccupied([&](size_t i){occupied.push_back(i);});
            check(std::is_sorted(occupied.begin(),occupied.end())&&occupied.size()==count,"bit iteration");
        }
    }
    rejects<std::out_of_range>([&]{field.set(n,1);});
    rejects<std::out_of_range>([&]{field.fill(1,size_t(-1),1);});
    rejects<std::invalid_argument>([&]{field.visitChanges(Field(n-1),[](size_t){});});
    rejects<std::length_error>([]{Field tooBig(maxCells+1);});
}
void geometry() {
    rejects<std::invalid_argument>([]{Grid grid({0,0,0},1,{1,2000000000,3});});
    rejects<std::invalid_argument>([]{Grid grid({0,0,0},0,{1,1,1});});
    Grid grid({-2,-2,-2},1,{4,4,4});
    check(!grid.locate({2,0,0})&&grid.locate({-2,-2,-2})==Cell{0,0,0},"half-open chart");
    check(grid.neighbour(0,0,-1)==-1&&grid.neighbour(0,2,1)==16&&grid.neighbour(5,1,-1)==1,"face neighbours");
    Occupancy empty(grid.size()),edited(grid.size());
    edited.set(grid.index(3,2,0),true);
    edited.set(grid.index(3,3,0),true);
    edited.set(grid.index(0,0,1),true);
    std::vector<Cell> spans;
    visitChangedColumns(grid,empty,edited,[&](int z,int first,int end){spans.push_back({z,first,end});});
    check(spans==std::vector<Cell>{{0,3,4},{1,0,1}},"column change spans");
    Occupancy line(grid.size());
    line.fill(0,4,true);
    const auto split=partition(grid,line,{3});
    check(split.pieces==std::vector<std::vector<uint32_t>>{{0,1},{2,3}}&&split.labels[2]==1,"broken bond split");
    rejects<std::length_error>([&]{partition(grid,line,{3},1);});
    check(partition(grid,line).labels.empty(),"int labels allocated for intact bonds");
    Volume v(grid);
    check(v.edit(Operation::Union,Shape::Box,{.5,.5,.5},glm::dvec3(.5))==1,"add");
    auto hit=v.raycast({5,.5,.5},{-3,0,0},4);
    check(hit&&hit->distance==4&&hit->normal.x==1&&hit->cell==Cell{2,2,2},"negative axis");
    check(!v.raycast({5,.5,.5},{-3,0,0},3.99)&&!v.raycast({5,2,.5},{-1,0,0},9),"ray clipping");
    hit=v.raycast({.2,.2,.2},{1,1,1},0);
    check(hit&&hit->distance==0,"inside");
    hit=v.raycast({-1,-1,-1},{1,1,1},3);
    check(hit&&std::abs(hit->distance-std::sqrt(3.))<1e-12,"tied DDA crossings");
    hit=v.sweep({-1,1.3,.5},{1,0,0},.5,3);
    check(hit&&std::abs(hit->distance-.6)<1e-12&&hit->point.y==1,"rounded edge contact");
    check(!v.sweep({-1,1.4,1.4},{1,0,0},.5,3),"expanded box false contact");
    const auto pinned=v;
    check(v.edit(Operation::Union,Shape::Sphere,{1.5,1.5,1.5},glm::dvec3(.1))==1,"sphere");
    check(v.clusters().size()==2&&v.clusters(2).empty(),"diagonal connectivity");
    check(v.settle()==2&&v.settle()==0&&v.occupied(2,0,2),"settle");
    check(v.edit(Operation::Intersect,Shape::Box,{.5,-1.5,.5},glm::dvec3(.1))==1,"intersect");
    check(v.removeSphere({.5,-1.5,.5},.1)==1&&!v.cells().count()&&pinned.occupied(2,2,2),"damage");
    check(v.edit(Operation::Union,Shape::Box,{0,0,0},glm::dvec3(2))==64,"full grid");
    check(v.edit(Operation::Subtract,Shape::Box,{0,0,0},glm::dvec3(1))==8,"subtract");
    check(v.clusters().front().count==56,"connected shell");
}
void rayReference() {
    Grid grid({-1,-2,-3},.25,{11,13,16});
    Occupancy mask(grid.size());
    std::mt19937 random(13);
    for(size_t i=0;i<mask.size();++i)if(random()%9==0)mask.set(i,true);
    Volume v(grid,mask);
    std::uniform_real_distribution<double> r(-4.,4.);
    for(int k=0;k<1500;++k) {
        const glm::dvec3 o{r(random),r(random),r(random)},d=glm::normalize(glm::dvec3{r(random),r(random),r(random)});
        double expected=10;
        mask.visitOccupied([&](size_t i){
            const auto lo=grid.origin()+glm::dvec3(i%11,i/11%13,i/143)*.25;
            const auto a=(lo-o)/d,b=(lo+glm::dvec3(.25)-o)/d;
            const auto near=std::max({0.,std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)});
            if(near<=std::min({expected,std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)}))expected=near;
        });
        const auto hit=v.raycast(o,d,10);
        check(hit?std::abs(hit->distance-expected)<1e-10:expected==10,"DDA differs from dense reference");
    }
}
void changes() {
    const std::map<int,int> before{{1,10},{2,20},{3,30},{5,50}},after{{2,20},{3,31},{4,40}};
    std::vector<int> events;
    visitObjectChanges(before,after,[](int a,int b){return ChangeFlags{false,false,a!=b};},
        [&](int key,ChangeKind kind,ChangeFlags flags){
            if(kind==ChangeKind::Updated)check(flags.pose&&!flags.geometry&&!flags.material,"pose classified as content");
            events.push_back(kind==ChangeKind::Removed?-key:kind==ChangeKind::Updated?10*key:key);
        });
    check(events==std::vector<int>{-1,30,4,-5},"ordered object change set");
}
void publications() {
    SnapshotStore<Snapshot,4> store;
    Snapshot state(Grid({0,0,0},1,{4,4,4}));
    store.publish(std::make_shared<const Snapshot>(state));
    const auto pin=store.current();
    advance(state,true,false);
    store.publish(std::make_shared<const Snapshot>(state));
    check(store.current()->contentRevision==1&&store.history().size()==2,"motion dirtied content");
    advance(state,false,true);
    state.materials.set(13,12);
    const auto pending=std::make_shared<const Snapshot>(state);
    struct Abort {};
    rejects<Abort>([&]{store.publish(pending,[&](const auto&){
        check(store.current()->revision==2,"premature publication");
        rejects<std::logic_error>([&]{store.publish(pending);});
        throw Abort{};
    });});
    check(store.current()->revision==2&&store.history().size()==2,"failed publication");
    store.publish(pending);
    check(!pin->materials[13]&&store.current()->materials[13]==12&&store.history().size()==1,"edit snapshot");
    rejects<std::logic_error>([&]{store.publish(pending);});
    std::atomic<bool> done{false},bad{false},ready{false};
    std::thread reader([&]{
        do {
            const auto s=store.current();
            if(s->tick+2!=s->revision||s->materials[13]!=12)bad=true;
            ready=true;
        } while(!done);
    });
    while(!ready)std::this_thread::yield();
    for(int i=0;i<2000;++i) {
        advance(state,true,false);
        store.publish(std::make_shared<const Snapshot>(state));
    }
    done=true;
    reader.join();
    check(!bad&&store.history().size()==4&&store.history().front()->tick==1998,"snapshot rotation");
    state.revision=Version::limit;
    rejects<std::overflow_error>([&]{advance(state,true,true);});
}
}
int main() try {
    pageContract<bool>();pageContract<uint16_t>();geometry();rayReference();changes();publications();
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
