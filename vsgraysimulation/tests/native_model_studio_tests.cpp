#include "../app/web_view/NativeModelStudio.h"
#include "../app/web_view/ModelObservation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace vsgraysim::gui;
using namespace std::chrono_literals;
using Json = nlohmann::json;

void require(bool ok, const char* error) {
    if (!ok) throw std::runtime_error(error);
}

vsgraysim::render::NativeVoxelFrame renderReady(NativeModelStudio& studio, const Json& camera) {
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    do {
        if (auto frame = studio.render(camera, 0.)) {
            const auto pixels = frame->displayBytes();
            require(!pixels.empty() && pixels.size() == size_t(frame->extent.width)*frame->extent.height*4,
                    "incomplete Vulkan readback");
            require(frame->solidInstances == 1 && frame->solidFallbackObjects.empty(),
                    "model did not use the native solid renderer");
            return std::move(*frame);
        }
        std::this_thread::sleep_for(2ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("asynchronous voxel import timed out");
}
}

int main() try {
    const auto definition = Json::parse(R"({
        "format":"voxel-scene-v1",
        "objects":[{"id":"preview","position_m":[0,0,0],
                    "source":{"type":"box","dimensions":[9,5,3],"cell_size_m":0.25},
                    "material":{"density_kg_m3":1000,"temperature_k":300},
                    "physics":{"motion":"static"}}]
    })");
    NativeModelStudio studio({{"representation","voxel"},{"rotation_deg",{0.,0.,0.}},{"definition",definition}});
    Json camera{{"yaw_deg",149.},{"pitch_deg",-23.},{"zoom",1.0},
                {"pick_cell",{{"seq",1},{"x",.5},{"y",.5}}}};
    const auto first = renderReady(studio,camera);
    const auto center = studio.pick().at("cell");
    require(!center.is_null(), "center ray missed the preview voxel");
    camera["model_rotation_deg"]={0.,90.,0.};
    camera["pick_cell"]["seq"]=2;
    const auto second = renderReady(studio,camera);
    require(!studio.pick().at("cell").is_null() && studio.pick().at("cell") != center,
            "rotated picking did not change the visible face");
    require(second.solidPagesUploaded==0, "rotation uploaded unchanged voxel pages");
    require(!std::ranges::equal(first.displayBytes(),second.displayBytes()),"model rotation did not affect the image");
    camera["zoom"]=2.;
    camera["pick_cell"]={{"seq",3},{"x",.01},{"y",.01}};
    renderReady(studio,camera);
    require(studio.pick().at("cell").is_null(), "miss retained an old pick");
    std::cout << "PASS native model studio, rotation, page reuse, and picking\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
