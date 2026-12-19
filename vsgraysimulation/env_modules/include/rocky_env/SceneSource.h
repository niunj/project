#include <rocky_env/SensorScenario.h>
#pragma once
#include <rocky_env/SensorMaterial.h>
#include <rocky_env/SensorDesc.h>
#include <array>
/// @file SceneSource.h —— 多传感器仿真渲染: 场景数据源抽象 (设计文档 §3/§14)。
///
/// 职责 (设计文档 §14 gap#1 场景数据源升级):
///   把场景 JSON (workspace/scenes/*.scenario.json) 解析为场景对象描述
///   (几何 + ENU 变换 + 热属性面组), 并构建 VSG 热场景图 —— 观察口与传感器
///   共享同一几何 (共享资产层 "数据源唯一" 原则)。
///
/// 顶点格式与 createThermalScene() 完全一致:
///   binding0 pos (vec3, ENU 米, Y-up) + binding1 props (vec2: T_kelvin, emissivity)
///   → sensor_rad.vert/frag 零改动即可消费场景驱动几何。
///   binding2 mat_idx (uint32, B2): RT 材质表索引 (radar_x_params) —— 光栅管线
///   不声明该 binding (缓冲绑而不读, 合法), BandRT rchit/B6 消费。
///
/// 首步范围约定 (精确实装项见设计文档 §14.3):
///   - WGS84→ENU: geo_anchor 锚点 + objects[].platform.position_geo
///     (纯数学 GeoFrame 变换, 不依赖 rocky 运行时);
///   - 热属性: face_groups[].lwir_params{base_temp[K], emissivity} +
///     thermal.parts[]{temp_k, face_group} 覆盖;
///   - 网格: 由调用方注入 MeshLoader (vsgXchange assimp), 库本体零 vsgXchange 依赖;
///     面组温度按 face_range/face_count 比例映射 (assimp 不保证 OBJ 面序,
///     精确面组烘焙属场景设计侧职责);
///   - 地面: 三级链 —— TerrainProvider (.vsgterrain) > rocky 地表高程网格
///     (GeoElevationQuery 桥) > 常高平面兜底; 温度取 terrain 对象面组;
///   - 旋转: 首步不应用 (rotation_deg 预留)。
#ifndef ROCKY_ENV_SCENE_SOURCE_H
#define ROCKY_ENV_SCENE_SOURCE_H

#include <vsg/core/ref_ptr.h>
#include <vsg/maths/vec2.h>
#include <vsg/maths/vec3.h>
#include <vsg/maths/vec4.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace vsg {
class Node;
}

namespace rockyenv {
namespace sensor {

// ===========================================================================
// 几何构建 (描述 → VSG 图)
// ===========================================================================

/// 材质槽信息 (TV 彩色批次: map_Kd 贴图 + Kd 漫反射色)。
struct MeshSlotInfo {
    std::string map_kd;    ///< map_Kd 路径 token (空 = 无贴图, 用 Kd 纯色)
    vsg::vec4 kd = vsg::vec4(0.7f, 0.7f, 0.7f, 1.0f);   ///< Kd 漫反射色
};

/// 网格加载结果: 三角形汤 + 可选 uv/贴图槽通道 (TV 彩色批次)。
/// uvs 与 vertices 同序 (逐三角形 3 顶点各一 uv); tri_slots 逐三角形给出
/// 材质槽号 (索引 slots, 与 objloader 材质桶 VID 序一致)。
struct MeshLoadResult {
    std::vector<vsg::vec3> vertices;   ///< 三角形汤 (每三角形 3 顶点, 网格局部系)
    std::vector<vsg::vec2> uvs;        ///< 逐顶点 uv (与 vertices 等长; 空 = 无 uv)
    std::vector<uint32_t> tri_slots;   ///< 逐三角形贴图槽号 (空 = 全 0 无贴图)
    std::vector<MeshSlotInfo> slots;   ///< 材质槽表 (VID 序; 与 tri_slots 配套)
};

/// 网格加载回调: 绝对路径 → MeshLoadResult。
/// 由调用方注入 (sensor_viewer 用 vsg 内建/vsgXchange/loadObjNode 三级链),
/// 库本体不依赖 vsgXchange。uv/tri_slots 为空 = 网格无贴图资产 (旧行为)。
using MeshLoader = std::function<bool(const std::string& abs_path,
                                      MeshLoadResult& result)>;

/// P3 地形网格数据 (TerrainProvider 输出; ENU Y-up, 三角形汤)。
/// temp_k/emissivity ≤ 0 → 回退 data.ground 缺省。
struct TerrainMeshData {
    std::vector<vsg::vec3> vertices;   ///< 三角形汤 (ENU 米, 已含高程)
    float temp_k = 0.0f;               ///< 地形温度 (K; 0 = 用场景 ground 缺省)
    float emissivity = 0.0f;           ///< 地形发射率 (0 = 用场景 ground 缺省)
    // ---- 批次3: 逐顶点热属性 (空/≤0 → 回退整网格 temp_k/emissivity) ----
    std::vector<float> vertex_temp_k;      ///< 逐顶点温度 (K, 与 vertices 等长)
    std::vector<float> vertex_emissivity;  ///< 逐顶点发射率 (与 vertices 等长)
};

/// P3 地形注入回调: 由调用方提供真实地形三角形 (如 .vsgterrain →
/// TerrainSystem 高度场 → 三角形汤)。返回 false/空 → 平面兜底。
using TerrainProvider = std::function<bool(TerrainMeshData&)>;

/// B1 贴图亮度回调: map_Kd 路径 → 平均亮度 (0..1); <0 = 未知 (该贴图不调制)。
/// 由宿主注入 (库本体零 vsgXchange/贴图解码依赖, 与 MeshLoader 同原则)。
using TextureLuminance = std::function<float(const std::string& map_kd)>;

/// 批次3 海面网格数据 (OceanProvider 输出; ENU Y-up, 三角形汤, 相位冻结)。
struct OceanMeshData {
    std::vector<vsg::vec3> vertices;       ///< 波面三角形汤 (ENU 米, 含波高)
    std::vector<float> vertex_temp_k;      ///< 逐顶点温度 (空/≤0 → sea_temp_k)
    std::vector<float> vertex_emissivity;  ///< 逐顶点发射率 (空/≤0 → 0.98 水面缺省)
    std::vector<uint8_t> face_flags;       ///< 逐三角形: 0=水面 1=白沫 (空 = 全水面)
    float sea_temp_k = 291.0f;             ///< 海表温度 (K)
    RadarMaterial water_material;          ///< 水面材质 (谱反照率/镜面 → 太阳耀斑)
    RadarMaterial foam_material;           ///< 白沫材质 (发射率/反照率全 0 = 复用水面)
};

/// 批次3 海面注入回调: IOceanSampler 波面真值 → RT 三角形汤 (传感器链
/// 海面背景)。返回 false/空 → 场景无海面 (既有行为)。
using OceanProvider = std::function<bool(OceanMeshData&)>;

/// rocky 地表高程查询桥 (WGS84 度/米): (lat_deg, lon_deg) → 椭球高 elev_m。
/// 宿主注入 (gui 侧地球地表查询的
/// lambda 包装; env_modules 不依赖 gui 头)。未注入/不可用 → 地面回退常高平面。
using GeoElevationQuery = std::function<bool(double lat_deg, double lon_deg,
                                             double& elev_m)>;

/// 构建结果: 场景图 + ENU 包围盒 (相机自适应) + RT 材质表 (B2)。
struct ThermalScene {
    vsg::ref_ptr<vsg::Node> node;
    vsg::dvec3 bound_min{0.0, 0.0, 0.0};
    vsg::dvec3 bound_max{0.0, 0.0, 0.0};
    bool has_bounds = false;
    uint32_t triangle_count = 0;
    /// RT 材质表 (索引 = 顶点 binding2 材质索引): [0] = 地形, 其后按
    /// (对象, 面组) 去重分配; BandRT 下发 SSBO, rchit/B6 按 matIdx 取用。
    std::vector<RadarMaterial> materials;
    /// 贴图槽表 (TV 彩色批次: 顶点 binding4 槽号索引本表)。[0] = 无贴图缺省,
    /// 其后按 map_kd 路径跨网格去重; 空 = 场景无贴图资产。
    /// map_kd 路径由调用方 (A3 SharedSceneResources) 加载进 texture2DArray。
    std::vector<MeshSlotInfo> tex_slots;
};

/// 构建 VSG 热场景图 (观察口与传感器口共享, 画家序: 地面→海面→对象)。
///   mesh 对象: loader 成功 → 逐三角形面组温度映射; 失败 → 程序化盒体回退;
///   程序化对象: 按 type 尺寸盒体 (首面组温度, 其余面组仅网格有意义);
///   地面: terrainProvider 命中 → 真实地形汤; 否则 elevationQuery + geo_anchor
///   有效 → rocky 地表高程网格 (锚点 ENU 平面 + 逐顶点真实高程);
///   均不可用 → 常高平面兜底 (范围随对象分布自适应, 无真实高程/遮挡);
///   海面 (批次3): oceanProvider 命中 → 波面三角形汤 (白沫分面组, 相位冻结);
///   工况 (P4): thermalState 非空且对象 thermal_states 命中 → 温度 × 倍率
///   (CLI > 场景 JSON 顶层 > base, 调用方解析优先级后传入)。
/// B1 贴图亮度升温: textureLuminance 有效且 solarHeatK>0 时, 有贴图的面按
///   T_baked = T + (1-亮度)·solarHeatK 烘焙 (暗面白天吸热更热; 同一温度
///   面组内按贴图内容分出温度层次, 红外细节来源)。无贴图面不调制。
/// 索引 uint32 (支持大网格; createThermalScene 的 ushort 仅小场景适用)。
ThermalScene buildThermalSceneGraph(const SceneData& data, MeshLoader loader = {},
                                    TerrainProvider terrainProvider = {},
                                    const std::string& thermalState = {},
                                    OceanProvider oceanProvider = {},
                                    TextureLuminance textureLuminance = {},
                                    float solarHeatK = 0.0f,
                                    GeoElevationQuery elevationQuery = {});

} // namespace sensor
} // namespace rockyenv

#endif // ROCKY_ENV_SCENE_SOURCE_H
