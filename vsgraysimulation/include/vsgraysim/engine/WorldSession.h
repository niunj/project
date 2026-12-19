#pragma once
#include <vsgraysim/nature/Landscape.h>
#include <array>
#include <cstdint>
#include <optional>
#include <memory>
#include <string>
#include <string_view>
namespace vsgraysim::sdk {
using Vector=std::array<double,3>;
struct Version {
    std::uint64_t tick,revision,content,landscape;
    double seconds;
};
struct BusinessFrame {
    Version version;
    std::uint64_t serial;
    std::string platforms,presentation,equipment; // JSON, serialized only on request
};
struct Hit { std::string object; double distance; Vector position,normal; };
// Single owner thread, immutable layer snapshots may be read on workers.
class World {
public:
    World();
    ~World();
    void open(const std::string& sceneFile);
    void load(std::string_view checkpoint,const std::string& sourcePath={});
    std::string save() const;
    Version version() const;
    // Pin a read-only simulation generation for multiple cameras or queries.
    World pin() const;
    std::optional<BusinessFrame> business() const;
    bool paused() const;
    void pause(bool);
    void advance(double seconds);
    void edit(std::string_view commands,std::uint64_t expectedRevision);
    std::optional<Hit> raycast(Vector origin,Vector direction,double range,bool groundOnly=false) const;
    // Transient visual splash in the local chart at the current world time.
    // Shared by this world's cameras. No water or no free packet returns false.
    bool emitWaterImpact(water::XZ center,float radiusM,float speedMps,std::uint32_t seed);
    nature::Snapshot landscape() const;
    nature::Snapshot preview(const nature::Snapshot&,const nature::Edits&) const;
    void commit(const nature::Snapshot&,std::uint64_t expectedWorldRevision);
    void undo(const nature::Snapshot&,std::uint64_t expectedWorldRevision);
private:
    friend class Viewport;
    friend class Simulation;
    struct State;
    explicit World(std::unique_ptr<State>);
    std::unique_ptr<State> state_;
};
}
