#pragma once
#include <cmath>

namespace vsgraysim::optics {
// Nominal camera edges in micrometres. These are not lab measurements.
inline double cameraResponse(bool longwave,double um) {
    auto edge=[](double x){return 1./(1.+std::exp(-4.*x));};
    return longwave?edge((um-8.50)/.40)*edge((13.-um)/.40):
                    edge((um-3.60)/.15)*edge((4.80-um)/.15);
}
}
