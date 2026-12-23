#pragma once

#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <nlohmann/json.hpp>
#include <memory>
#include <optional>

namespace vsgraysim::gui {

// A model session submits the same native Vulkan pages, camera and display
// overlays as the Earth viewport. Measurements continue to use the physical
// model snapshot rather than the display's model pose or optical lamps.
class NativeModelStudio {
public:
    explicit NativeModelStudio(const nlohmann::json& specification);
    ~NativeModelStudio();
    NativeModelStudio(const NativeModelStudio&)=delete;
    NativeModelStudio& operator=(const NativeModelStudio&)=delete;

    std::optional<render::NativeVoxelFrame> render(const nlohmann::json& camera,double seconds);
    foundation::DeviceId deviceId() const;
    static bool animates(const nlohmann::json& camera);
    const nlohmann::json& pick() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};

}
