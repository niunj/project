#pragma once
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>
#include <memory>
#include <functional>
#include <span>

namespace vsgraysim::render {
// A bounded high-resolution cloud laboratory.  It deliberately models one
// cloud first: the same GPU state is used by rendering, collision wakes and
// later sensor sampling.  World coordinates are local ENU metres.
struct GpuVoxelCloudConfig {
    uint32_t width = 96;
    uint32_t height = 64;
    uint32_t depth = 96;
    float voxelSizeMetres = 24.f;
    glm::vec3 originMetres{-1152.f, 700.f, -1152.f};
    uint32_t pressureIterations = 20;
    uint32_t maxColliders = 32;
    /// Deterministic weather-pattern seed for the reset pass. Fixed per
    /// configuration so rebasing the laboratory never redraws the weather;
    /// it must not be derived from the simulation clock.
    uint32_t weatherSeed = 0x5EED2026u;
};

struct GpuCloudCollider {
    uint64_t id = 0;
    glm::vec3 centreMetres{};
    float radiusMetres = 12.f;
    glm::vec3 velocityMetresPerSecond{};
    float coupling = 1.f;
};

/// One destructive/forcing event injected into the cloud microphysics:
/// an explosion, engine plume or weapon blast. Unlike a collider wake it
/// carries energy: a hot expanding core that evaporates liquid water and
/// rain, plus a radial velocity impulse that physically displaces the
/// surrounding voxel air. Units are local ENU metres / Kelvin / m/s.
struct GpuCloudImpulse {
    glm::vec3 centreMetres{};
    float radiusMetres = 60.f;
    float temperatureKickK = 40.f;          ///< core temperature perturbation
    float radialVelocityMetresPerSecond = 55.f; ///< expanding shock velocity
    float dissipation = 1.f;                ///< 0..1 fraction of liquid removed in core
    float durationSeconds = 1.5f;           ///< how long the impulse keeps acting
};

struct GpuVoxelCloudFrame {
    double simulationSeconds = 0.0;
    float stepSeconds = 1.f / 30.f;
    glm::vec3 ambientWind{};
    float ambientVapourMixingRatio = .0095f;
    float ambientTemperatureK = 285.15f;
    float ambientPressurePa = 90000.f;
    float lapseRateKPerMetre = .0065f;
    float gravity = 9.80665f;
    float condensationRate = 2.2f;
    float evaporationRate = .45f;
    float buoyancy = 1.f;
    float waterLoading = 1.f;
    float vorticityConfinement = .18f;
    float velocityDamping = .018f;
    float solarHeatingKPerSecond = .0015f;
    float wakeSeconds = 8.f;
    float displacement = .95f;
    float cloudCover = .5f;
    std::vector<GpuCloudCollider> colliders;
    /// Destructive/forcing impulses for this step (explosions, plumes).
    /// Applied inside the microphysics pass with energy, not just displacement.
    std::vector<GpuCloudImpulse> impulses;
};

// One simulation-thread owner. Queue work overlaps CPU simulation.
// Only reading a field or reusing a busy slot waits on its fence.
class NativeCloudSolver {
public:
    explicit NativeCloudSolver(GpuVoxelCloudConfig config={});
    ~NativeCloudSolver();
    void advance(const GpuVoxelCloudFrame&,uint32_t substeps=1);
    void reset();
    // Persistent planes only. Scratch advection and divergence are overwritten every substep.
    std::vector<glm::vec4> checkpoint();
    void restore(uint64_t revision, std::span<const glm::vec4> planes);
    std::span<const glm::vec4> readThermodynamics();
    // Enqueue on the owner thread. Invoke the returned reader on one
    // consumer thread. Its immutable mapping lives until the reader is freed.
    using Readback=std::function<std::span<const glm::vec4>()>;
    Readback stageThermodynamics();
    const GpuVoxelCloudConfig& config() const;
    uint64_t revision() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
