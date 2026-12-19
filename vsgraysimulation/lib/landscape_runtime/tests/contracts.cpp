#include <vsgraysim/nature/Landscape.h>
#include <stdexcept>
#include <set>
using namespace vsgraysim::nature;
void check(bool ok){if(!ok)throw std::runtime_error("landscape contract failed");}
template<class F> void reject(F f) {
    try { f(); } catch(const std::exception&) {return;}
    throw std::runtime_error("invalid edit succeeded");
}
int main(){
    Landscape world;
    auto original=world.snapshot();
    Edits changes;
    changes.profile.emplace().terrain.relief=1.5f;
    changes.ground={{1,{{-10,-10},{-6,10}},"path",.2f,true}};
    changes.water={{2,{WaterBody::River},{{{0,-10},4,2,4,2},{{0,10},2,4,8,6}},2},
                   {3,{WaterBody::Lake},{{{1,0}},{{8,0}},{{8,5}},{{1,5}}},1}};
    changes.water[1].optics.fetchM=312;
    changes.water[1].optics.currentMps=vsgraysim::water::XZ{.06f,.12f};
    changes.plants={{4,{{-10,-10},{10,10}},"grass",.9f,.17f,25,51}};
    const auto a=world.preview(original,changes);
    check(!original.sample({0,0}).water&&a.sample({0,0}).water.has_value());
    auto zones=a.waterZones();
    check(zones.size()==2&&zones.front().profile.body==WaterBody::River&&zones.front().nodes[1][3]==6);
    check(zones[1].profile.currentMps==changes.water[1].optics.currentMps&&original.waterZones().empty());
    auto river=a.sample({0,0});
    check(river.water->level==3&&river.water->depth==3&&river.water->shoreDistance==3&&
          river.water->velocity.z==4&&river.plant==0);
    auto state=vsgraysim::water::evaluate(river.water->renderProfile(),2,{});
    check(state.flow[0]==0&&state.flow[1]==4);
    check(a.sample({1,1}).water->id==2&&a.sample({6,1}).water->id==3);
    check(!a.sample({-8,3}).plant&&!a.sample({-4,3},40).plant&&a.sample({-4,3}).plant==4);
    world.commit(a);
    reject([&]{world.commit(a);});
    Landscape other;
    reject([&]{other.commit(a);});
    other.load(other.snapshot(),a.encode());
    check(other.snapshot().encode()==a.encode());
    const auto tile=a.tile({{-10,-10},{10,10}},20);
    check(tile.texels.size()==400&&tile.revision==1&&tile.texels[210].water->id==2);
    auto roots=[&](double x0,double x1){
        std::set<std::pair<double,double>> result;
        for(auto v:a.distribute({{x0,-10},{x1,10}},.61)){
            check(v.root.x>=-6&&!a.sample(v.root).water);
            result.emplace(v.root.x,v.root.z);
        }
        return result;
    };
    auto west=roots(-10,1.6),east=roots(1.6,10);
    const auto count=west.size()+east.size();
    west.insert(east.begin(),east.end());
    check(count>0&&count==west.size()&&west==roots(-10,10));
    std::swap(changes.water[1].nodes[1],changes.water[1].nodes[2]);
    reject([&]{world.preview(a,changes);});
    reject([&]{world.load(a,"{}");});
    check(world.snapshot().revision()==1);
    world.undo(a);
    check(world.snapshot().revision()==2&&world.snapshot().encode()==original.encode());
    reject([&]{world.commit(a);});
}
