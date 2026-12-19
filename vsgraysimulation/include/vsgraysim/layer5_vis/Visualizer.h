#pragma once
/// @file Visualizer.h
/// @brief Standalone Vulkan output with camera navigation and ImGui.
#include <vsgraysim/layer5_vis/SimulationViewport.h>
#include <memory>
#include <functional>
#include <vector>
#include "vsgraysim/layer0_phys/AtmosphereModel.h"
#include "vsgraysim/layer0_phys/CrossInductionRules.h"

namespace vsgraysim {

class Visualizer : public SimulationViewport {
public:
    Visualizer();
    ~Visualizer() override;
    void bindScene(SceneBuilder& scene) override;

    /// Initialise the Vulkan output with a single window of the given size.
    bool init(int width, int height) override;

    /// Replace the list of cross-induction paths to draw this frame.
    void setCrossInductionPaths(const std::vector<CrossInductionPath>& paths) override;

    /// Update the atmospheric overlay (e.g. fog density, aerosol color)
    /// driven by the current AtmosphereModel.
    void updateAtmosphereOverlay(const AtmosphereModel& atm) override;

    /// Per-band sensor image update (RGBA float, width*height*4).
    void updateSensorImage(uint32_t band_channel,
                           uint32_t width, uint32_t height,
                           const std::vector<float>& image) override;

    /// Run the viewer's frame loop once; returns false when the viewer
    /// should close.
    bool frame() override;

    /// Close the viewer.
    void close() override;

    /// Register a per-frame ImGui draw callback (called each frame by
    /// the ImGui overlay).  Returns false when the overlay is not
    /// available (e.g. headless / no ImGui support).
    bool addImGui(std::function<void()> draw);

    /// True when the in-viewport ImGui overlay is active.
    bool imguiAvailable() const;

    /// Access the shared sensor device (nullptr in headless mode).
    rockyenv::sensor::SensorDevicePtr sensorDevice() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

using VisualizerPtr = std::shared_ptr<Visualizer>;

} // namespace vsgraysim
