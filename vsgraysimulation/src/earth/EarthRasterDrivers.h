#pragma once

#if VSGRAYSIM_EARTH_RASTER
#include <gdal.h>
#include <mutex>

namespace vsgraysim::earth::detail {

inline void registerEarthRasterDrivers() {
    static std::once_flag registered;
    std::call_once(registered,[]{GDALAllRegister();});
}

}
#endif
