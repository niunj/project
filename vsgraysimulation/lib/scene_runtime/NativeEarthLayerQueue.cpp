#include <vsgraysim/render/NativeEarthLayerQueue.h>
#include <vsgraysim/render/VoxelTaskScheduler.h>
#include <iterator>

namespace vsgraysim::render {

struct NativeEarthLayerQueue::State {
    struct Layer {
        NativeVoxelScene scene;
        NativeEarthStats stats;
    };
    std::unique_ptr<NativeEarthTileSource> source;
    NativeEarth selector;
    std::future<Layer> pending;
    // Join before destroying selector/source. Geometry slices still use
    // the common pool, so this coordinator must not occupy a slice worker.
    VoxelTaskScheduler coordinator{1};
};

NativeEarthLayerQueue::NativeEarthLayerQueue(std::unique_ptr<NativeEarthTileSource> source)
    :state_(std::make_unique<State>()) {
    if(!source)throw std::invalid_argument("missing terrain tile source");
    state_->source=std::move(source);
}
NativeEarthLayerQueue::~NativeEarthLayerQueue()=default;

void NativeEarthLayerQueue::begin(const NativeVoxelScene& scene,NativeEarthView view,NativeEarthSettings settings) {
    auto& state=*state_;
    if(state.pending.valid())throw std::logic_error("unpublished Earth layer");
    State::Layer layer;
    layer.scene.anchor=scene.anchor;
    layer.scene.revision=scene.revision;
    layer.scene.contentRevision=scene.contentRevision;
    layer.scene.tick=scene.tick;
    layer.scene.ocean=scene.ocean;
    state.pending=state.coordinator.submit(VoxelTaskScheduler::Kind::Terrain,
        [&state,view,settings=std::move(settings),layer=std::move(layer)]() mutable {
            const auto start=std::chrono::steady_clock::now();
            layer.stats=state.selector.append(layer.scene,*state.source,view,settings);
            layer.stats.selectionMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            layer.stats.asyncBuild=true;
            return std::move(layer);
        });
}

NativeEarthStats NativeEarthLayerQueue::publish(NativeVoxelScene& scene) {
    auto& pending=state_->pending;
    if(!pending.valid())throw std::logic_error("no Earth layer in progress");
    const auto start=std::chrono::steady_clock::now();
    auto [layer,stats]=pending.get();
    stats.publishWaitMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    if(layer.anchor!=scene.anchor||layer.tick!=scene.tick||layer.revision!=scene.revision||
       layer.contentRevision!=scene.contentRevision)
        throw std::logic_error("Earth layer belongs to a different snapshot");
    if(scene.geometry.size()+layer.geometry.size()>UINT32_MAX||scene.textures.size()+layer.textures.size()>UINT32_MAX)
        throw std::length_error("Earth layer exceeds page addressing range");
    // The foreground may have appended local imagery while this cover was
    // built. Resolve the generated page indices only at publication.
    for(auto& draw:layer.draws) {
        draw.geometry+=uint32_t(scene.geometry.size());
        if(draw.texture!=UINT32_MAX)draw.texture+=uint32_t(scene.textures.size());
    }
    scene.geometry.reserve(scene.geometry.size()+layer.geometry.size());
    scene.textures.reserve(scene.textures.size()+layer.textures.size());
    scene.draws.reserve(scene.draws.size()+layer.draws.size());
    scene.solids.reserve(scene.solids.size()+layer.solids.size());
    const auto append=[](auto& dst,auto& src){
        dst.insert(dst.end(),std::make_move_iterator(src.begin()),std::make_move_iterator(src.end()));
    };
    append(scene.geometry,layer.geometry);
    append(scene.textures,layer.textures);
    append(scene.draws,layer.draws);
    append(scene.solids,layer.solids);
    scene.earthDemand=std::move(layer.earthDemand);
    scene.localOceanCoverage=layer.localOceanCoverage;
    return stats;
}

}
