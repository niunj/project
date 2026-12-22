#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>

#include <vsgraysim/render/NativeEarth.h>

namespace vsgraysim::terrain {

class TerrainImageryStream {
public:
    struct Stats {
        uint32_t lowPages=0,mediumPages=0,detailPages=0,highPages=0,pendingPages=0,failedPages=0;
        uint64_t budgetBytes=0,selectedBytes=0,cacheBytes=0,decodedBytes=0,reboundBytes=0;
        double prepareMs=0.;
        uint32_t mergedDecodes=0,predictedPages=0,predictedHits=0,predictedGpuHints=0;
    };

    TerrainImageryStream(const render::NativeVoxelScene& seed, const std::filesystem::path& manifest);
    ~TerrainImageryStream();
    TerrainImageryStream(const TerrainImageryStream&)=delete;
    TerrainImageryStream& operator=(const TerrainImageryStream&)=delete;

    // Fork an unused baseline, sharing immutable texture pages only.
    std::unique_ptr<TerrainImageryStream> createView() const;

    // Offline capture only. Drain current jobs without binding a page or advancing the camera.
    void waitForDecodes() const;

    // Replace the inner clip only when the survey continuation is resident.
    void configureBackdrop(render::NativeEarthSettings&) const;

    // Apply once to a fresh frame copied from the same archive, before appending
    // camera-dependent globe pages. Its original image remains the low tier.
    Stats apply(render::NativeVoxelScene& frame, const render::NativeVoxelView& view,
                uint32_t width, uint32_t height, bool nonblocking=false, uint64_t budgetBytes=UINT64_MAX);

private:
    TerrainImageryStream()=default;
    struct State;
    std::unique_ptr<State> state_;
};

}
