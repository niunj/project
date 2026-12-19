#pragma once
#include <vsg/app/CompileManager.h>
#include <vsg/app/RecordAndSubmitTask.h>
#include <vsg/ui/FrameStamp.h>
#include <memory>

namespace vsgraysim::render {

// A generation belongs to the frame graph it was compiled for. Background
// terrain jobs retain the generation even while the viewport is resized.
class SceneCompiler {
public:
    using ContextSelectionFunction = std::function<bool(vsg::Context&)>;
    explicit SceneCompiler(vsg::RecordAndSubmitTask&);
    ~SceneCompiler();
    vsg::CompileResult compile(vsg::ref_ptr<vsg::Object>,ContextSelectionFunction = {});
private:
    struct State;
    std::unique_ptr<State> state_;
};

// One graphics queue per output. WSI, UI events and presentation are handled
// by the host. The legacy draw recorder only receives already scheduled work.
class SceneFrameExecutor {
public:
    void bind(vsg::CommandGraphs);
    vsg::CompileResult compile();
    void publish(const vsg::CompileResult&);
    bool advanceToNextFrame();
    void close() { running_=false; }
    bool active() const {return running_;}
    vsg::FrameStamp* getFrameStamp() const {return stamp_.get();}
    void deviceWaitIdle();
    VkResult waitForFences(size_t slot,uint64_t timeout);
    void assignInstrumentation(vsg::ref_ptr<vsg::Instrumentation>);
    vsg::RecordAndSubmitTasks recordAndSubmitTasks;
    std::shared_ptr<SceneCompiler> compileManager;
private:
    bool running_=true;
    vsg::time_point start_=vsg::clock::now();
    vsg::ref_ptr<vsg::FrameStamp> stamp_=vsg::FrameStamp::create();
};
}
