#pragma once

#include <nlohmann/json.hpp>
#include <cstdint>
#include <string>
#include <string_view>

namespace vsgraysim::earth {
struct VoxelSceneSnapshot;

// Controlled synthetic signal published alongside a versioned scene snapshot.
class RadioValidation {
public:
    explicit RadioValidation(nlohmann::json request);
    void select(std::string_view mode);
    nlohmann::json sample(const VoxelSceneSnapshot&);
private:
    void prepare(const VoxelSceneSnapshot&);
    nlohmann::json request_, cases_;
    std::string mode_="free";
    uint64_t content_=0, revision_=1;
    double preparationMs_=0.;
};
}
