#include <vsgraysim/engine/Resources.h>
#include <iostream>
using namespace vsgraysim::sdk;
int main(int argc,char** argv)try {
    auto& r=Resources::shared();
    if(!r.enabled())throw std::runtime_error("resource database unavailable");
    std::string cmd=argc>1?argv[1]:"stats";
    if(cmd=="index"&&argc==3)r.indexScene(argv[2]);
    else if(cmd=="scan"&&argc==3)r.indexLibrary(argv[2]);
    else if(cmd=="register"&&argc==4)r.index({{argv[2],argv[3]}});
    else if(cmd=="list"&&argc==3){
        for(size_t offset=0;;offset+=500){
            auto page=r.find(argv[2],500,offset);
            for(auto& item:page)std::cout<<item.path<<'\t'<<item.bytes<<'\t'<<item.generation<<'\n';
            if(page.size()<500)break;
        }
        return 0;
    }
    else if(cmd=="invalidate"&&argc==3)r.invalidate(argv[2]);
    else if(cmd=="trim"&&argc==3) {
        std::string value=argv[2];
        if(value.empty()||value.find_first_not_of("0123456789")!=std::string::npos||std::stoull(value)>65536)
            throw std::invalid_argument("invalid MiB limit");
        r.trim(std::stoull(value)<<20);
    }
    else if(cmd!="stats")throw std::invalid_argument("voxel_resources stats | scan ROOT | index SCENE | register CATEGORY FILE | list CATEGORY | invalidate FILE | trim MiB");
    for(bool computed:{false,true})for(auto& g:r.groups(computed))
        std::cout<<(computed?"computed":"source")<<'\t'<<g.category<<'\t'<<g.count<<'\t'<<g.bytes<<'\n';
    auto s=r.stats();
    std::cout<<"assets="<<s.sources<<" products="<<s.products<<" payload_bytes="<<s.bytes<<'\n';
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
