#pragma once
#include <vector>
#include <vsgraysim/engine/Interaction.h>
#include <vsgraysim/engine/WorldSession.h>

namespace vsgraysim::sdk {
struct Camera {
    // Metres in the world's east/up/south chart, or Earth-fixed coordinates.
    Vector eye{0,5,12},target{0,0,0},up{0,1,0};
    unsigned width=1280,height=720;
    double verticalFovDegrees=60,nearM=.1,farM=30000000;
    float exposure=1;
    bool earthFixed=false;
};
struct Frame {
    Version version;
    std::uint64_t serial;
    unsigned width,height;
    bool pendingTiles;
    std::string terrainError;
    std::vector<std::uint8_t> rgba;
};
// One per camera. A device is acquired lazily on first render.
class Viewport {
public:
    Viewport();
    ~Viewport();
    void configure(const std::string& earthCatalog,std::string_view environment="{}");
    void setCamera(const Camera&);
    // Two ordered slots. A full queue or a resize with frames in flight
    // returns false without consuming a serial or changing selection history.
    bool submit(const World&);
    std::optional<Frame> poll();
    Frame render(const World&); // synchronous convenience on an empty queue
    std::optional<BusinessFrame> business(std::uint64_t displayedSerial) const;
    engine::PickResult pick(std::uint64_t displayedSerial,engine::ViewPoint normalized) const;
private:
    std::optional<Frame> collect(bool wait);
    struct State;
    std::unique_ptr<State> state_;
};
}
