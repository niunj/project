#pragma once
#include <vsgraysim/task_runtime/TaskExecutor.h>

namespace vsgraysim::earth {
enum class SceneTaskKind:std::size_t {Target,Terrain,Cloud,Ocean,Scene,Count};

// Scoped to one scene load. Tasks must not mutate the published world.
class SceneTasks {
    using Executor=tasks::TaskExecutor<std::size_t(SceneTaskKind::Count)>;
    static Executor::Policy policy(unsigned workers,unsigned targets) {
        if(!workers||workers>8||!targets||targets>workers)
            throw std::invalid_argument("scene task workers must be 1..8 with bounded target concurrency");
        // Independent raster handles. Bound tile memory and leave room for
        // other lanes. Environment and publication work stay serial per lane.
        return {workers,{targets,std::clamp(workers-1,1u,3u),1,1,1},{0,1,2,3,4}};
    }
    Executor executor_;
public:
    explicit SceneTasks(unsigned workers=4,unsigned targetConcurrency=2)
        :executor_(policy(workers,targetConcurrency)) {}
    template<class F> auto submit(SceneTaskKind kind,F&& fn) {
        return executor_.submit(std::size_t(kind),std::forward<F>(fn));
    }
};
}
