#include <vsgraysim/compute/Recipe.h>
#include <iostream>
using namespace vsgraysim::compute;
void check(bool ok){if(!ok)throw std::runtime_error("compute recipe contract failed");}
void reject(std::vector<Recipe> defs) {
    try{Registry r(std::move(defs));}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("bad recipe accepted");
}
int main(){
    using enum Scope;
    reject({{"a",1,World,{"b"}}});
    reject({{"a",1,World,{"b"}},{"b",1,World,{"a"}}});
    reject({{"a",1,View,{}},{"a",2,View,{}}});
    reject({{"a",1,World,{"b"}},{"b",1,Frame,{}}});
    auto make=[](uint32_t v){return Registry({{"sky",v,World,{"gas"}},{"gas",1,Persistent,{}},
        {"wave",1,World,{}},{"sea",1,View,{"sky","wave"}},{"cloud",2,Frame,{"sky"}},{"unused",1,World,{}}});};
    auto plan=[&](uint64_t view,uint64_t frame,uint64_t gas,uint32_t version){
        int count=0;
        auto p=make(version).plan({"cloud","sea","sky","cloud"},[&](auto id){
            ++count;return Stamp{{id=="gas"?gas:0},7,view,frame};
        });
        check(count==5&&p.outputs[0]==p.outputs[3]&&p.jobs[0].recipe=="gas");
        return p.jobs;
    };
    auto a=plan(1,1,1,1),b=plan(2,2,1,1),c=plan(1,1,2,1),d=plan(1,1,1,2);
    check(a[1].key==b[1].key&&a[2].key!=b[2].key&&a[4].key!=b[4].key);
    check(a[3].key==c[3].key&&a[4].key!=c[4].key&&a[1].key!=d[1].key);
    std::vector<Recipe> shared{{"0",1,Persistent,{}}};
    for(int i=1;i<40;++i){
        std::vector<std::string> inputs{std::to_string(i-1)};
        if(i>1)inputs.push_back(std::to_string(i-2));
        shared.push_back({std::to_string(i),1,Persistent,std::move(inputs)});
    }
    Registry diamond(std::move(shared));
    auto read=[](const auto&){return Stamp{};};
    auto one=diamond.plan({"39"},read);
    auto many=diamond.plan({"20","39"},read);
    check(one.jobs.size()==40&&one.jobs.back().key.value.size()<4096);
    check(one.jobs.back().key==many.jobs.at(many.outputs[1]).key);
    std::cout<<"compute recipes OK\n";
}
