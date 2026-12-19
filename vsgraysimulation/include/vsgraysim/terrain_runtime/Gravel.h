#pragma once
#include <array>
#include <cstdint>
#include <vector>
namespace vsgraysim::terrain {
struct Pebble {
    float x,z,radius,aspect,rise,yaw,tone;
};
// Stable world-space candidates over one half-open four metre square.
// The caller accepts them only after testing material and surface support.
std::vector<Pebble> gravel(int column,int row);
}
