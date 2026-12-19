#pragma once
#include <vsgraysim/engine/WorldSession.h>
#include <complex>

namespace vsgraysim::sdk {
struct Device {
    std::uint32_t id,platform;
    std::string name,model;
    bool powered;
};
struct Signal {
    enum class Type { Visible, Infrared, Radar, Sar, Sonar };
    Type type;
    std::uint64_t frame,revision;
    double seconds;
    unsigned width=0,height=0;
    std::vector<float> values;
    std::vector<std::complex<float>> iq;
};
class Subscription {
public:
    explicit Subscription(std::uint32_t deviceId);
    ~Subscription();
    std::uint64_t power(bool);
    std::optional<Signal> latest(std::optional<std::uint64_t> surfaceRevision={}) const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
class Simulation {
public:
    explicit Simulation(const std::string& topic,std::string_view options="{}");
    ~Simulation();
    static std::string inspect(const std::string& project);
    static std::string publish(const std::string& path,std::string_view topic);
    std::vector<Device> devices() const;
    bool step(bool keepRunning=false);
    void pause(bool);
    bool pollMeasurements();
    std::string diagnostics() const;
    // Bind once. Successful steps and paused equipment updates publish automatically.
    void bind(World& observer) const;
    void setCourse(std::uint32_t platform,double headingDegrees,double speedMps);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
