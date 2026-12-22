#include <vsgraysim/engine/ComputedResources.h>
#include <fstream>
#include <stdexcept>
using namespace vsgraysim::sdk;
int main() {
    namespace fs=std::filesystem;
    const auto root=fs::current_path()/"resource-example";
    fs::create_directories(root);
    const auto input=root/"example.obj";
    std::ofstream(input)<<"v 0 1 0\n";
    using namespace vsgraysim::compute;
    Registry registry({{"obj",2,Scope::Persistent,{}},{"vertex-count",1,Scope::Persistent,{"obj"}},
                       {"sky",1,Scope::World,{}}});
    auto plan=registry.plan({"vertex-count","sky"},[](auto&){return Stamp{};});
    try {
        persistentComputation(plan.jobs.at(plan.outputs[1]),"test",{});
        return 2;
    }catch(const std::invalid_argument&){}
    auto recipe=persistentComputation(plan.jobs.at(plan.outputs[0]),"example",{{"model",input}},1);
    {
        Resources db(root,1<<20);
        db.indexLibrary(root);
        db.reuse(recipe,[&]{
            std::ifstream stream(input);
            uint8_t vertices=0;
            for(std::string line;std::getline(stream,line);)if(line.starts_with("v "))++vertices;
            return Resources::Bytes{vertices};
        });
    }
    Resources reopened(root,1<<20);
    auto out=reopened.reuse(recipe,[]()->Resources::Bytes{throw std::runtime_error("unexpected rebuild");});
    return reopened.find("model").size()!=1||out.at(0)!=1||reopened.stats().hits!=1;
}
