#pragma once
#include <string>
#include <cstdint>
#include <vector>

namespace vsgraysim::asset {
std::string sha256(const std::vector<uint8_t>& bytes);
}
