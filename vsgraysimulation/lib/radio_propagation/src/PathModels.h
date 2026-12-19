#pragma once

#include <vsgraysim/radio/Propagation.h>

namespace vsgraysim::radio::detail {
Evaluation aeronautical(const Values&);
Evaluation terrestrial(const Values&,const std::vector<TerrainProfileSample>&);
}
