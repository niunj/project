#pragma once

namespace simcore::geo {
/// 地理锚点: 局部作业坐标系在地球上的位置与朝向。
struct GeoAnchor {
    double lat_deg     = 25.078;   ///< 纬度 (度), 默认台北附近
    double lon_deg     = 121.772;  ///< 经度 (度)
    double alt_m       = 0.0;      ///< 椭球高 (米)
    double heading_deg = 0.0;      ///< grid heading clockwise from true north (degrees)

    static constexpr double kEarthA  = 6378137.0;                 ///< WGS84 长半轴 (m)
    static constexpr double kEarthE2 = 0.0066943799901413165;      ///< 第一偏心率平方
};

} // namespace simcore::geo

// Preserve the original qualified name for forward declarations and ABI.
namespace vsgraysim::spatial { using simcore::geo::GeoAnchor; }
