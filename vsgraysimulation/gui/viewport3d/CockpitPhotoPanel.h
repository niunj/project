#pragma once
#include <nlohmann/json.hpp>
#include <array>
#include <string>
#include <QImage>

#include <vsgraysim/render/NativeVoxelScene.h>

namespace vsgraysim::viewport3d {
// Seat view instrument textures. The live scene and all telemetry are independent of this artwork.
class CockpitPhotoPanel {
public:
    CockpitPhotoPanel();
    ~CockpitPhotoPanel();
    bool configure(const nlohmann::json&);
    bool spatialRequested() const;
    std::shared_ptr<const render::NativeTexturePage> nativeArtwork();
    std::shared_ptr<const render::NativeTexturePage> nativeLegendLight(unsigned detent,float brightness);
    std::shared_ptr<const render::NativeTexturePage> nativeInstruments(
        const nlohmann::json& telemetry,bool fresh,float lamp,float daylight,
        const std::array<std::string,2>& pages);
private:
    nlohmann::json layout_;
    std::shared_ptr<const render::NativeTexturePage> nativeArtwork_,nativeInstruments_;
    std::array<std::shared_ptr<const render::NativeTexturePage>,3> nativeLegend_;
    QImage nativeGrips_;
    nlohmann::json instrumentState_;
    bool nativeArtworkLoaded_=false;
    bool dirty_=true;
};
}
