#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace vsgraysim::engine {
// Independent of Qt, Vulkan, CUDA and IPC. Coordinates are relative to the
// displayed content rectangle, excluding window borders and letterboxing.
struct ViewPoint {
    double x,y;
    static std::optional<ViewPoint> fromPixels(double x,double y,double width,double height) {
        if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(width)||!std::isfinite(height)||
           width<=0||height<=0||x<0||y<0||x>width||y>height)return {};
        return ViewPoint{x/width,y/height};
    }
};
struct PickResult {
    enum class Status { Expired, Miss, Hit };
    Status status=Status::Expired;
    uint64_t revision=0;
    std::string object;
    std::array<uint32_t,3> cell{};
    bool cap=false;
    uint32_t rgba=0;
};
}
