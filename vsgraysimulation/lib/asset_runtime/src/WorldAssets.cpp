#include <vsgraysim/engine/Resources.h>
#include <vsgraysim/world/WorldAssets.h>
#include <stdexcept>
#include <cstdio>

namespace vsgraysim::world {
namespace fs=std::filesystem;
std::shared_ptr<const WorldAssets> WorldAssets::resolve(const fs::path& scene,const fs::path& reference) {
    const bool conventional=reference.empty();
    if(conventional&&scene.filename()!="detail.vscene.json")return {};
    if(scene.empty()&&reference.is_relative())throw std::invalid_argument("relative world assets require a scene path");
    const auto path=(reference.is_absolute()?reference:fs::absolute(scene).parent_path()/
                    (conventional?fs::path("roam.json"):reference)).lexically_normal();
    if(conventional&&!fs::is_regular_file(path))return {};
    // Registration is best effort. Missing optional display assets or a
    // read-only catalog must not prevent opening a physical scene.
    try {
        if(!scene.empty()&&scene.filename()=="detail.vscene.json")
            sdk::Resources::shared().indexScene(scene);
        else if(path.filename()=="roam.json")sdk::Resources::shared().indexScene(path);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"Scene resource registration skipped: %s\n",e.what());
    }
    return std::make_shared<const WorldAssets>(WorldAssets{path});
}
}
