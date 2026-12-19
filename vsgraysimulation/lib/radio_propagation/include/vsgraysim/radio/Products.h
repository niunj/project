#pragma once

#include <nlohmann/json_fwd.hpp>

namespace vsgraysim::radio {

nlohmann::json modelCatalog();
nlohmann::json evaluateProduct(const nlohmann::json& request);
nlohmann::json modelCurves();

} // namespace vsgraysim::radio
