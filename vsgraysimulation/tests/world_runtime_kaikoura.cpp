#include <vsgraysim/engine/Runtime.h>
#include <vsgraysim/engine/SceneReadView.h>
#include <vsgraysim/broker/VoxelEquipmentSource.h>
#include <vsgraysim/world/WorldRuntime.h>
#include <vsgraysim/world/WorldAssets.h>
#include "../src/broker/CoastalQueryPages.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace vsgraysim;
namespace fs=std::filesystem;
void check(bool value,const char* what) {if(!value)throw std::runtime_error(what);}

static void checkCoast(const earth::VoxelSceneSnapshotPtr& full){
    using namespace earth;
    auto name=(fs::temp_directory_path()/"coast-query-XXXXXX").string();
    check(::mkdtemp(name.data()),"create temporary archive");
    struct Cleanup {std::string path; ~Cleanup(){std::error_code ec;fs::remove_all(path,ec);}} cleanup{name};
    VoxelSceneSnapshotPtr projected;
    {
        VoxelLiveArchiveWriter writer(name);
        const auto file=writer.publish(full);
        VoxelSceneReadView reader(&coastal::project);
        const auto descriptor=voxelSceneDescriptor(full,file);
        check(descriptor.value("static_translations",0)==1,"compact publication");
        projected=reader.update(descriptor);
    } // History must still work after the writer releases its components.
    check(projected->objects.size()==full->objects.size(),"projection object count");
    int terrain=0,structure=0,total=0;
    auto compare=[&](glm::dvec3 origin){
        std::array<glm::dvec3,9> rays;
        for(int i=0;i<9;++i)rays[i]=glm::normalize(glm::dvec3(.01*(i%3-1),-1.,.01*(i/3-1)));
        VoxelSceneSnapshot selected;
        const auto& subset=coastal::candidates(*projected,origin,rays,1800.,selected);
        for(const auto& d:rays){
            const auto a=raycastVoxelScene(*full,origin,d,1800.);
            const auto b=raycastVoxelScene(subset,origin,d,1800.);
            check(bool(a)==bool(b),"changed hit/miss");
            ++total;
            if(!a)continue;
            check(a->object==b->object&&a->distance==b->distance&&a->normal==b->normal&&a->position==b->position,
                  "changed closest hit");
            terrain+=full->objects.at(a->object).role=="terrain";
            structure+=full->objects.at(a->object).role=="structure";
        }
    };
    for(const auto& [id,o]:full->objects){
        if(o.role!="structure"&&o.role!="terrain")continue;
        check(!projected->objects.at(id).volume,"static page decoded eagerly");
        check(o.pose(full->tick,full->fixedStep)==projected->objects.at(id).pose(full->tick,full->fixedStep),
              "compact pose mismatch");
        const auto& vertices=o.surface().vertices();
        if(!vertices.empty())compare(o.pose(full->tick,full->fixedStep)*vertices.front()+glm::dvec3(0,100,0));
    }
    compare({-400,300,-400});
    compare({3000,300,3000});
    std::cout<<"Exact query rays "<<total<<" terrain "<<terrain<<" structures "<<structure<<std::endl;
    check(terrain&&structure,"missing geometry class");
}

int main(int argc,char** argv) try {
    if(argc!=2)throw std::invalid_argument("expected Earth topic");
    if(!fs::is_regular_file(argv[1]))return 77;
    const auto project=engine::projects().open(argv[1]);
    const auto manifest=fs::path(project.scenePath).parent_path()/"roam.json";
    if(!fs::is_regular_file(manifest))return 77;
    auto run=engine::createRun(project,engine::Json::object());
    run->deferEarthContextToHost();
    const auto feed=run->worldRuntime();
    const auto initial=feed->read();
    VoxelSceneReadView reader;
    const auto read=[&] {
        const auto p=feed->read();
        const auto remote=reader.update(run->hostEarthContext().at("voxel_scene"));
        const auto& local=*p->frame->scene;
        check(local.tick==remote->tick&&local.revision==remote->revision&&
              local.contentRevision==remote->contentRevision,"remote version");
        check(remote->visualAssets&&local.visualAssets&&remote->visualAssets->manifest==manifest&&
              local.visualAssets->manifest==manifest,"archive lost source bindings");
        check(remote->objects.size()==local.objects.size()&&remote->scenePresentation==p->frame->presentation,
              "remote presentation mismatch");
        for(const auto& [id,object]:local.objects) {
            const auto& item=remote->objects.at(id);
            check(object.pose(local.tick,local.fixedStep)==item.pose(remote->tick,remote->fixedStep),
                  "remote transform changed");
        }
        return remote;
    };
    auto a=read();
    checkCoast(a);
    check(run->tick(false)&&feed->paused(),"single step did not pause");
    auto b=read();
    check(a->visualAssets==b->visualAssets&&a->tick+1==b->tick&&initial->frame->scene->tick==a->tick,
          "ordinary motion invalidated visual asset identity");
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
