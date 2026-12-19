#pragma once
#include <vsgraysim/task_runtime/TaskExecutor.h>

namespace vsgraysim::render {

// One process-wide rendering budget. Give staging four slots, voxel
// preparation two, and lighting and terrain one each per round.
class VoxelTaskScheduler {
public:
    enum class Kind { Upload, Voxel, Lighting, Terrain };
    static VoxelTaskScheduler& shared() {
        static VoxelTaskScheduler pool;
        return pool;
    }
    explicit VoxelTaskScheduler(unsigned count=std::clamp(std::thread::hardware_concurrency()/2,2u,8u))
        :executor_({count,{count,count,count,count},{0,1,0,2,0,1,0,3},256}) {}
    template<class F> auto submit(Kind kind,F&& fn) {
        return executor_.submit(std::size_t(kind),std::forward<F>(fn));
    }
    template<class F> auto trySubmit(Kind kind,F&& fn) {
        return executor_.trySubmit(std::size_t(kind),std::forward<F>(fn));
    }
    template<class F> void parallelFor(Kind kind,std::size_t count,F&& fn) {
        executor_.parallelFor(std::size_t(kind),count,std::forward<F>(fn));
    }
private:
    tasks::TaskExecutor<4> executor_;
};
}
