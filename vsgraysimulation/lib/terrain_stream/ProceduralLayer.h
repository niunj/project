#pragma once
#include <vsgraysim/render/NativeVoxelScene.h>
#include <vsgraysim/procedural_world/Model.h>
#include <functional>

namespace vsgraysim::terrain {
// Material bindings and GPU-facing pages are private to the presentation adapter.
class ProceduralLayer {
    using Texture=std::shared_ptr<const render::NativeTexturePage>;
    struct Material {
        Texture texture;
        std::array<float,4> surface{1,.8f,0,0};
    };
    struct Group {
        std::string parent, key;
        std::array<float,3> center;
        std::vector<std::pair<unsigned,std::shared_ptr<const render::NativeGeometryPage>>> pages;
    };
    std::array<Material,static_cast<unsigned>(procedural::Finish::Count)> palette_;
    std::vector<Group> groups_;
public:
    ProceduralLayer(const std::filesystem::path&,const std::array<double,4>&,
                    const std::function<Texture(const std::filesystem::path&)>&);
    void append(render::NativeVoxelScene&,const render::NativeVoxelView&) const;
};
}
