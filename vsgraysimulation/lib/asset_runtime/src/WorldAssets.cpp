#include <vsgraysim/world/WorldAssets.h>
#include <stdexcept>

namespace vsgraysim::world {
namespace fs=std::filesystem;
std::shared_ptr<const WorldAssets> WorldAssets::resolve(const fs::path& scene,const fs::path& reference) {
    const bool conventional=reference.empty();
    if(conventional&&scene.filename()!="detail.vscene.json")return {};
    if(scene.empty()&&reference.is_relative())throw std::invalid_argument("relative world assets require a scene path");
    const auto path=(reference.is_absolute()?reference:fs::absolute(scene).parent_path()/
                    (conventional?fs::path("roam.json"):reference)).lexically_normal();
    if(conventional&&!fs::is_regular_file(path))return {};
    return std::make_shared<const WorldAssets>(WorldAssets{path});
}
}
