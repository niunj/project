#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace vsgraysim::compute {

// No device handles, wall clock or camera state in a persistent identity.
// IDs and parameters must use a stable, domain-specific encoding.
enum class Scope : uint8_t { Persistent, World, View, Frame };
struct Recipe {
    std::string id;
    uint32_t version;
    Scope scope;
    std::vector<std::string> inputs;
};
struct Stamp {
    std::vector<uint64_t> parameters;
    uint64_t world=0,view=0,frame=0;
};
struct Key {
    // An exact, length-delimited encoding. Hashes are only for bucket selection.
    std::string value;
    bool operator==(const Key&) const=default;
};
struct Job {
    Key key;
    std::string recipe;
    std::vector<size_t> dependencies;
    uint32_t version;
    Scope scope;
};
struct Plan {
    std::vector<Job> jobs;
    std::vector<size_t> outputs;
};

class Registry {
public:
    explicit Registry(std::vector<Recipe> definitions) {
        for(auto& d:definitions) {
            if(d.id.empty()||!d.version||d.scope>Scope::Frame)
                throw std::invalid_argument("invalid compute recipe");
            auto id=d.id;
            if(!recipes_.emplace(id,std::move(d)).second)
                throw std::invalid_argument("duplicate compute recipe "+id);
        }
        std::map<std::string,bool> seen;
        auto visit=[&](auto&& self,const Recipe& d)->void {
            if(auto it=seen.find(d.id);it!=seen.end()){
                if(!it->second)throw std::invalid_argument("compute dependency cycle at "+d.id);
                return;
            }
            seen[d.id]=false;
            for(const auto& id:d.inputs){
                auto dep=recipes_.find(id);
                if(dep==recipes_.end()||dep->second.scope>d.scope)
                    throw std::invalid_argument("missing or shorter-lived compute input "+id);
                self(self,dep->second);
            }
            seen[d.id]=true;
        };
        for(auto& entry:recipes_)visit(visit,entry.second);
    }
    const Recipe& get(const std::string& id)const{return recipes_.at(id);}
    // One immutable snapshot per plan. Resolve only reachable inputs, once,
    // in dependency order. Unrelated edits do not invalidate other branches.
    Plan plan(const std::vector<std::string>& outputs,
              const std::function<Stamp(const std::string&)>& read)const {
        Plan result;
        std::map<std::string,size_t> resolved;
        std::vector<size_t> prefixSizes;
        std::vector<size_t> visited;
        auto visit=[&](auto&& self,const std::string& id)->size_t {
            if(auto it=resolved.find(id);it!=resolved.end())return it->second;
            const auto& d=get(id);
            Job job{{},id,{},d.version,d.scope};
            for(const auto& input:d.inputs)job.dependencies.push_back(self(self,input));
            auto state=read(id);
            auto& key=job.key.value;
            key.reserve(72+id.size()+state.parameters.size()*8);
            auto number=[&](uint64_t x){for(int i=0;i<8;++i)key.push_back(char((x>>(8*i))&255));};
            auto field=[&](const std::string& s){number(s.size());key+=s;};
            field(id);number(d.version);number(uint8_t(d.scope));
            if(d.scope>=Scope::World)number(state.world);
            if(d.scope>=Scope::View)number(state.view);
            if(d.scope>=Scope::Frame)number(state.frame);
            number(state.parameters.size());
            for(auto x:state.parameters)number(x);
            number(job.dependencies.size());
            for(const auto& dep:d.inputs)field(dep);
            const auto index=result.jobs.size();
            prefixSizes.push_back(key.size());
            visited.push_back(index);
            // Each record is self-delimiting. Include each ancestor once,
            // in root-local DFS order, independent of other requested outputs.
            auto append=[&](auto&& recurse,size_t i)->void {
                if(visited[i]==index)return;
                visited[i]=index;
                const auto& input=result.jobs[i];
                key.append(input.key.value,0,prefixSizes[i]);
                for(auto j:input.dependencies)recurse(recurse,j);
            };
            for(auto i:job.dependencies)append(append,i);
            resolved.emplace(id,index);
            result.jobs.emplace_back(std::move(job));
            return index;
        };
        for(const auto& id:outputs)result.outputs.push_back(visit(visit,id));
        return result;
    }
private:
    std::map<std::string,Recipe> recipes_;
};
}
