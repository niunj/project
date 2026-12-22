#pragma once
#include <vsgraysim/render/NativeVoxelScene.h>
#include <functional>
#include <unordered_map>

namespace vsgraysim::terrain {
// Immutable pages shared by all views of a survey. No collision, occupancy or
// sensor materials are authored here. Every draw retains its owning object ID.
struct FacadeFitting { render::NativeMatrix pose; uint32_t style; };
class FacadeRelief {
    using Texture=std::shared_ptr<const render::NativeTexturePage>;
    struct Shell {
        render::NativeVec3 origin;
        std::weak_ptr<const render::NativeGeometryPage> parent;
        Texture atlas;
        std::vector<FacadeFitting> fittings;
        render::NativeVec3 wallTint{.26f,.25f,.24f};
        render::NativeVec3 roofTint{};
        std::array<std::shared_ptr<const render::NativeGeometryPage>,5> pages;
    };
    Texture normal_,orm_;
    std::array<Texture,3> windowMaps_{},trimMaps_{};
    std::array<std::shared_ptr<const render::NativeGeometryPage>,7> modules_{};
    std::unordered_map<std::string,Shell> shells_;
public:
    FacadeRelief(const std::filesystem::path&,const render::NativeVoxelScene&,
                 const std::function<Texture(const std::filesystem::path&,render::NativeTextureEncoding)>&);
    void append(render::NativeVoxelScene&,const render::NativeVoxelView&) const;
};
}
