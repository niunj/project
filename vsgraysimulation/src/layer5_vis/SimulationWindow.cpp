#include <vsgraysim/Simulation.h>
#include <vsgraysim/layer5_vis/Visualizer.h>

namespace vsgraysim {
bool Simulation::init(const SimulationConfig& cfg) {
    if(cfg.headless)return initHeadless(cfg);
#ifdef VOXEL_WINDOWED_SDK
    return initConfigured(cfg,std::make_shared<Visualizer>());
#else
    return false;
#endif
}

}
