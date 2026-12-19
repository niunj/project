#pragma once
#include <vsgraysim/water_runtime/Propagation.h>
#include <vsgraysim/nature/SurfaceSystems.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace vsgraysim::nature {
// Local east-up-south chart, metres. These are presentation layers, never
// replacements for surveyed heights, physical occupancy or wave simulation.
using LayerId=std::uint64_t;
struct XZ { double x=0,z=0; };
struct Region {
    XZ min,max;
    bool contains(XZ p) const noexcept {
        return p.x>=min.x && p.z>=min.z && p.x<max.x && p.z<max.z;
    }
};
struct GroundLayer {
    LayerId id{};
    Region bounds;
    std::string material;
    float moisture=0;
    bool excludePlants=false;
    int priority=0;
};
struct WaterNode {
    XZ point;
    double level=0, depth=1, width=1, speed=0;
};
struct WaterLayer {
    LayerId id{};
    Water optics;
    // River is an open centreline. Lakes and ocean patches use simple rings.
    std::vector<WaterNode> nodes;
    int priority=0;
};
struct PlantLayer {
    LayerId id{};
    Region bounds;
    std::string species;
    float coverage=1, height=1, maxSlopeDegrees=90;
    std::uint32_t seed=0;
    int priority=0;
};
struct WaterHit {
    LayerId id{};
    Water optics;
    double level=0,depth=0,shoreDistance=0;
    XZ velocity;
    // Resolve local river spline velocity for a single drawn water patch.
    Water renderProfile() const {
        auto out=optics;
        if(out.body==WaterBody::River&&!out.currentMps)
            out.currentMps=water::XZ{float(velocity.x),float(velocity.z)};
        return out;
    }
};
struct SurfaceSample {
    LayerId ground=0,plant=0;
    float moisture=0,coverage=0,plantHeight=0;
    std::optional<WaterHit> water;
};
struct PlantInstance { LayerId layer; XZ root; float height,yawRadians; };
struct SurfaceTile {
    Region bounds;
    std::uint64_t revision;
    unsigned resolution;
    std::vector<SurfaceSample> texels; // row major +X then +Z
};
struct Edits {
    std::optional<Profile> profile;
    std::vector<LayerId> remove;
    std::vector<GroundLayer> ground;
    std::vector<WaterLayer> water;
    std::vector<PlantLayer> plants;
};
class Landscape;
class Snapshot {
public:
    std::uint64_t revision() const;
    const Profile& profile() const;
    bool hasProfile() const;
    const GroundLayer* ground(LayerId) const;
    const PlantLayer* plants(LayerId) const;
    const WaterLayer* water(LayerId) const;
    std::vector<water::Zone> waterZones() const;
    SurfaceSample sample(XZ point,float slopeDegrees=0) const;
    // Immutable render inputs. Optional terrain slope is in degrees, with
    // the same dimension and ordering as the generated tile.
    SurfaceTile tile(Region,unsigned resolution,const std::vector<float>& slope={}) const;
    // Lattice is chart-anchored, so splitting an area never reseeds it.
    std::vector<PlantInstance> distribute(Region,double spacingM,float slopeDegrees=0) const;
    std::string encode() const;
private:
    friend class Landscape;
    struct Data;
    explicit Snapshot(std::shared_ptr<const Data> data):data_(std::move(data)){}
    std::shared_ptr<const Data> data_;
};
class Landscape {
public:
    Landscape();
    Landscape(const Landscape&)=delete;
    Landscape& operator=(const Landscape&)=delete;
    // Single writer. Readers keep value snapshots across edits and undo.
    Snapshot snapshot() const {return active_;}
    Snapshot preview(const Snapshot& base,const Edits&) const;
    void commit(const Snapshot& preview);
    void undo(const Snapshot& expected);
    void load(const Snapshot& expected,std::string_view document);
private:
    Snapshot active_;
    std::optional<Snapshot> previous_;
};
}
