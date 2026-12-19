#pragma once

#include <vsgraysim/render/NativeEarth.h>

namespace vsgraysim::render {

// Single-producer viewport queue. The worker owns the selector and its source.
// Begin a layer before lighting and imagery preparation, then publish the
// complete cover once. No mutable scene, renderer or window crosses threads.
class NativeEarthLayerQueue {
public:
    explicit NativeEarthLayerQueue(std::unique_ptr<NativeEarthTileSource>);
    ~NativeEarthLayerQueue();
    void begin(const NativeVoxelScene&,NativeEarthView,NativeEarthSettings);
    NativeEarthStats publish(NativeVoxelScene&);
private:
    struct State;
    std::unique_ptr<State> state_;
};

}
