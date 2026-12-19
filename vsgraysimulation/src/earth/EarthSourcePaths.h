#pragma once
#include <nlohmann/json_fwd.hpp>
#include <string>

namespace vsgraysim::earth::tiles {
void configureLocalSources(const nlohmann::json& options);
std::string resolveUri(const std::string& ref,const std::string& document);
}
