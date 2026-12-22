#include <vsgraysim/engine/Resources.h>
#include <sqlite3.h>
#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <thread>
#include <iostream>
#include <stdexcept>
#ifdef __linux__
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace vsgraysim::sdk;
namespace fs=std::filesystem;
using Bytes=Resources::Bytes;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
int main()try{
    auto root=fs::temp_directory_path()/("resource-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    struct Clean {fs::path p;~Clean(){std::error_code ec;fs::remove_all(p,ec);}} clean{root};
    auto path=root/"wall.obj",mat=root/"paint.mtl";
    std::ofstream(path)<<"wall";
    std::ofstream(mat)<<"p0";
    Computation c{"geometry","bake","0.1m",1,{{"model",path},{"material",mat}},4};
    int built=0;
    auto build=[&](){return Bytes(4,uint8_t(++built));};
    {
        Resources store(root,1024);
        store.index({{"building",path},{"model",path}});
        require(store.find("building").size()==1&&store.stats().sources==1,"asset roles");
        require(store.reuse(c,build)==Bytes(4,1),"cold build");
    }
    {
        Resources store(root,1024);
        require(store.reuse(c,build)==Bytes(4,1)&&store.stats().hits==1,"restart");
        auto other=c;other.inputs.pop_back();
        require(store.reuse(other,build)==Bytes(4,2),"dependency key");
        std::ofstream(mat)<<"p1";
        require(store.reuse(c,build)==Bytes(4,3)&&store.stats().products==2,"generation eviction");
        require(store.reuse(other,build)==Bytes(4,2),"unrelated entry evicted");
        store.invalidate(mat);
        require(store.stats().products==1,"dependency invalidation");
        ++other.version;
        store.reuse(other,build);
        other.parameters+="x";
        store.reuse(other,build);
        require(store.stats().products==3&&built==5,"algorithm and parameter keys");
        store.trim(4);
        require(store.stats().bytes==4&&fs::exists(path)&&fs::exists(mat),"eviction changed assets");
        bool failed=false;
        try{store.reuse(c,[]{return Bytes(3);});}catch(const std::runtime_error&){failed=true;}
        require(failed&&store.stats().products==1,"truncated output");
        failed=false;
        try{store.reuse(c,[&]{std::ofstream(mat)<<"p23";return Bytes(4);});}catch(const std::runtime_error&){failed=true;}
        require(failed&&store.stats().products==1,"source changed during build");
        store.trim(0);
        store.reuse(c,build);
    }
    sqlite3* db=nullptr;
    require(sqlite3_open((root/"resources.sqlite3").c_str(),&db)==SQLITE_OK,"test database");
    require(sqlite3_exec(db,"UPDATE products SET payload=zeroblob(4)",nullptr,nullptr,nullptr)==SQLITE_OK,"corruption fixture");
    // An old v1 repository must be bootstrapped once, without resetting products.
    require(sqlite3_exec(db,"DROP TRIGGER product_added;DROP TRIGGER product_removed;"
                            "DROP TRIGGER product_resized;DROP TABLE product_totals",
                         nullptr,nullptr,nullptr)==SQLITE_OK,"v1 fixture");
    sqlite3_close(db);
    {
        Resources store(root);
        require(store.stats().products==1&&store.stats().bytes==4,"existing products not counted");
        auto value=store.reuse(c,build);
        require(store.stats().corrupt==1&&value==Bytes(4,7),"damaged result not rebuilt");
        store.trim(0);
        std::atomic<int> calls{};
        std::vector<std::future<Bytes>> tasks;
        for(int i=0;i<6;++i)tasks.emplace_back(std::async(std::launch::async,[&]{
            return store.reuse(c,[&]{++calls;std::this_thread::sleep_for(std::chrono::milliseconds(40));return Bytes(4,9);});
        }));
        for(auto& t:tasks)require(t.get()==Bytes(4,9),"thread result");
        require(calls==1,"duplicate work");
        Resources peer(root);
        require(peer.stats().bytes==4&&peer.stats().products==1,"duplicate charges");
        peer.trim(0);
        require(!store.stats().products&&!store.stats().bytes,"stale totals after peer eviction");
    }
#ifdef __linux__
    for(int i=0;i<3;++i){
        const auto pid=fork();
        require(pid>=0,"fork");
        if(pid==0){
            Resources worker(root);
            auto value=worker.reuse(c,[&]{
                std::ofstream(root/"calls",std::ios::app)<<"x";
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                return Bytes(4,31);
            });
            _exit(value==Bytes(4,31)?0:1);
        }
    }
    for(int i=0;i<3;++i){int status=0;require(wait(&status)>0&&WIFEXITED(status)&&!WEXITSTATUS(status),"worker failure");}
    require(fs::file_size(root/"calls")==1,"processes computed the same result");
#endif
    {
        Resources store(root);
        auto urgent=c;
        urgent.parameters="new probe";
        require(sqlite3_open((root/"resources.sqlite3").c_str(),&db)==SQLITE_OK,"competing database");
        require(sqlite3_exec(db,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)==SQLITE_OK,"hold publication");
        int calls=0;
        auto integrate=[&]{++calls;return Bytes(4,42);};
        auto frame=std::async(std::launch::async,[&]{return store.reuseInteractive(urgent,integrate);});
        const auto ready=frame.wait_for(std::chrono::seconds(1));
        sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);
        sqlite3_close(db);
        require(ready==std::future_status::ready&&frame.get()==Bytes(4,42)&&calls==1,
                "frame stalled or recomputed on contended write");
        require(store.reuseInteractive(urgent,integrate)==Bytes(4,42)&&calls==2,"cache did not resume");
        require(store.reuse(urgent,integrate)==Bytes(4,42)&&calls==2,"interactive key mismatch");
    }
    Resources disabled({});
    require(!disabled.enabled()&&disabled.reuse(c,build)==Bytes(4,8)&&disabled.stats().bypass==1,"disabled");
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
