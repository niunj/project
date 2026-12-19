#pragma once
#include "WaterRuntime.h"
#include <span>
#include <vector>
#include <deque>

namespace vsgraysim::water {
// Presentation only. Inputs and distances are in the local east/south chart.
struct Hull {
    uint64_t id;
    XZ center,axis,velocity;
    float length,beam,draft;
};
using Vector=std::array<float,4>;
struct Zone {
    nature::Water profile;
    std::vector<Vector> nodes; // x,z,full width,speed; a ring or river centreline
};
struct Swell { float amplitude,k,x,z; double omega,phase; };
struct Spray { Vector position,velocity; };
enum class SurfaceOutput { Reference, GpuInput };
// Each renderer advances its own two resident images only on successful submission.
struct SurfaceClock {
    double seconds=0;
    XZ origin{};
    std::array<double,4> anchor{};
    uint64_t bottomVersion=0;
    std::array<float,16> omega{};
    bool active=false;
};
struct SurfaceSteps {
    uint32_t steps=0;
    float dt=0;
    bool reset=false;
    std::array<int,2> offset{};
};
SurfaceSteps planSurface(const SurfaceClock& committed,const SurfaceClock& incoming);
struct alignas(16) SurfaceField {
    static constexpr int side=160;
    std::array<uint32_t,4> counts{}; // displacement, hulls, trail segments, spray emitters
    Vector origin{}; // xz, clock, sea datum
    std::array<Vector,16> hull{}; // position/axis, length/beam/draft/speed
    std::array<Vector,192> trail{}; // segment endpoints, age/beam/speed/life
    std::array<Spray,80> spray{};
    std::array<uint32_t,side*side> cells{}; // reference: snorm16 pair; native: float depth in metres
};
class SurfaceSimulation {
    struct Stamp {uint64_t id; double time; XZ point; float beam,speed;};
    std::deque<Stamp> history;
    struct Cell {float depth=0,h=0,old=0,foam=0,source=0;};
    std::vector<Cell> grid;
    std::vector<float> next,white;
    std::deque<std::pair<double,Spray>> jets;
    int64_t tick=0;
    double last=0;
    XZ corner{};
    bool active=false,ready=false;
    void step(std::span<const Swell>,XZ flow,float breaking,bool restart);
public:
    // Water depths, positive down. NaN denotes missing bathymetry.
    void setBottom(XZ origin,std::span<const float> depths,float missingFloorCutoff);
    void advance(SurfaceField&,double seconds,float level,std::span<const Swell>,
                 std::span<const Hull>,XZ flow,float breaking,SurfaceOutput=SurfaceOutput::Reference);
};
}
