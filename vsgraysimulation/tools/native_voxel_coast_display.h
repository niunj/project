#pragma once

#include <filesystem>

namespace vsgraysim::render {

void exportCoastDisplay(const std::filesystem::path& base,
    const std::filesystem::path& authored, const std::filesystem::path& output);

}
