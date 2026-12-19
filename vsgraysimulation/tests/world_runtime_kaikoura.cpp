#include <vsgraysim/engine/Runtime.h>
#include <vsgraysim/engine/SceneReadView.h>
#include <vsgraysim/world/WorldRuntime.h>
#include <vsgraysim/world/WorldAssets.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace vsgraysim;
namespace fs=std::filesystem;
void check(bool value,const char* what) {if(!value)throw std::runtime_error(what);}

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
    check(run->tick(false)&&feed->paused(),"single step did not pause");
    auto b=read();
    check(a->visualAssets==b->visualAssets&&a->tick+1==b->tick&&initial->frame->scene->tick==a->tick,
          "ordinary motion invalidated visual asset identity");
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
