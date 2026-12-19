#pragma once
// Export a Y-up local height field to north-up WGS84 GeoTIFF and a map manifest.
#include <simcore/GeoAnchor.h>
namespace vsgraysim::adapters {using GeoAnchor=simcore::geo::GeoAnchor;}

#include <cstdint>
#include <string>
#include <vector>

namespace vsgraysim { namespace adapters {

struct GeoTerrainExportParams {
    /// 编辑后的高度场 (n*n, 行优先 index = z*n + x, 单位米, 局部 ENU y)。
    const std::vector<double>* heights = nullptr;
    uint32_t n = 0;                 ///< 高度场每边采样数
    double   extent_m = 1000.0;     ///< 地形边长 (米), 决定地理覆盖跨度
    GeoAnchor anchor;               ///< 精细地形 footprint 中心 (lat/lon/alt)

    std::string out_dir;            ///< 输出目录
    std::string name = "detail_terrain";  ///< 文件名前缀
    bool write_imagery = true;      ///< 是否同时导有着色影像 GeoTIFF

    /// 可选粗地球 URI；留空由宿主继承底图，包内不写机器专属默认路径。
    std::string base_imagery_uri;
    std::string base_elevation_uri;
    int base_imagery_maxlevel = 3;
    int base_elevation_maxlevel = 5;
};

struct GeoTerrainExportResult {
    bool        ok = false;
    std::string dem_path;         ///< 高程 GeoTIFF (绝对路径)
    std::string imagery_path;     ///< 影像 GeoTIFF (绝对路径)
    std::string map_json_path;    ///< 地图 (绝对路径)
    std::string error;
};

/// 导出精细地形地理包 (GeoTIFF + .map.json)。
/// 失败时 result.ok=false 且 error 含 GDAL 错误信息。
GeoTerrainExportResult exportGeoTerrainPackage(const GeoTerrainExportParams& p);

}} // namespace vsgraysim::adapters
