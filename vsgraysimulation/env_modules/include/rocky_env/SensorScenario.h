#pragma once
#include <rocky_env/SensorDesc.h>
#include <rocky_env/SensorMaterial.h>
#include <map>
#include <glm/glm.hpp>
namespace rockyenv::sensor {
struct GeoAnchorSpec {
    double lat_deg = 0.0;
    double lon_deg = 0.0;
    double alt_m = 0.0;
    double heading_deg = 0.0;
    bool valid = false;
};

/// 热面组 (objects[].face_groups[].lwir_params + radar_x_params 同名映射)。
struct ThermalGroup {
    std::string group_id;
    uint32_t face_begin = 0;    ///< face_range 起点 (面索引, 0 基)
    uint32_t face_end = 0;      ///< face_range 终点 (闭区间)
    float temp_k = 300.0f;      ///< base_temp / base_temp_k (K); part 命中时为 part 值
    float emissivity = 0.90f;   ///< lwir_params.emissivity
    RadarMaterial radar;        ///< radar_x_params (缺省 rcs_lut_id=-1)
    bool part_override = false; ///< P4: 被 thermal.parts[] 按名覆盖 (part_override 标记)
};

/// 场景对象描述 (objects[] 元素的传感器渲染投影)。
struct SceneObjectDesc {
    std::string object_id;
    std::string faction;                 ///< red|blue|neutral (显控阵营色数据源)
    std::string type;                    ///< missile|uav|tank|... (程序化盒体尺寸推断)
    std::string mesh_path;               ///< 已解析绝对路径 (空 = 程序化几何)
    uint32_t face_count = 0;             ///< 声称面数 (face_range 归一化基准)
    glm::dvec3 position_enu{0.0, 0.0, 0.0};  ///< ENU 米 (X=East, Y=Up, Z=-North)
    glm::dvec3 rotation_deg{0.0, 0.0, 0.0};  ///< pitch/heading/roll degrees
    double scale = 1.0;
    bool from_geo = false;               ///< 位置来自 WGS84 position_geo 换算
    std::vector<ThermalGroup> thermal_groups;
    /// P4 工况温度倍率表 (objects[].thermal.states, JSON 对象 {"名": 系数})。
    /// --thermal-state 命中 → 该对象全部温度 (面组+兜底) × 系数。
    std::map<std::string, float> thermal_states;
    float fallback_temp_k = 300.0f;      ///< 无面组命中时的对象温度 (thermal.base_temp_k)
    float fallback_emissivity = 0.90f;
    RadarMaterial fallback_radar;        ///< 无面组命中时的雷达材质兜底

    /// 地形对象判定: 新 schema 以 type=="terrain" 为准; 兼容旧场景
    /// (terrain_ref=OBJ 时代) 的 mesh_path == terrain_ref 匹配。
    bool isTerrain(const std::string& terrain_ref) const {
        return type == "terrain" ||
               (!terrain_ref.empty() && mesh_path == terrain_ref);
    }
};

/// 地面材质描述 (传感器地面语义: 温度/发射率/雷达散射; 取 terrain 对象首面组)。
/// 几何由地形链提供: TerrainProvider (.vsgterrain) > rocky 地表高程网格
/// (GeoElevationQuery 桥) > 常高平面兜底 (范围随对象分布自适应)。
struct GroundDesc {
    double height = 0.0;         ///< 平面兜底高度 (m, ENU)
    float temp_k = 290.0f;       ///< terrain 对象面组温度, 缺省 290K
    float emissivity = 0.92f;
    RadarMaterial radar;         ///< terrain 面组 radar_x_params (sigma0_db/surface_rough)
};

/// 海面场景描述 (顶层 ocean 段; 批次3 海面进 RT + 海洋真值)。
struct OceanDesc {
    bool enabled = false;
    float sea_temp_k = 291.0f;   ///< 海表温度 (K; EnvAnswer.sea_surface_temp_k 同源)
    float sea_level = 0.0f;      ///< 海平面 ENU 高度 (m)
    float extent = 0.0f;         ///< 海面网格边长 (m); 0 = 随场景对象分布自适应
    float fft_patch_size = 3200.0f; ///< 周期波场边长 (m, 有限正数；与 extent 独立)
};

/// 已解析场景 (SceneDataSource 输出)。
struct SceneData {
    GeoAnchorSpec anchor;        ///< ENU 锚点 (WGS84); 无 geo_anchor 时 valid=false
    /// 场景地形引用 (原始值): 地形工程 (.ter/.vsgterrain) | rocky 地形包
    /// (.map.json) | 空 = 仅 rocky 粗底图。OBJ 地表模型走 objects[] (type=terrain)。
    std::string terrain_ref;
    std::string scene_name;
    std::vector<SceneObjectDesc> objects;
    std::vector<SensorDesc> sensors;  ///< 场景驱动传感器注册表 (B1)
    GroundDesc ground;
    OceanDesc ocean;             ///< 批次3: 海面场景声明 (enabled=false = 无海洋)
    /// P4: 顶层缺省工况名 (JSON "thermal_state"; CLI --thermal-state 优先于此)
    std::string default_thermal_state;
    /// 统计 (日志/验证)
    uint32_t mesh_count = 0;         ///< 声明网格的对象数
    uint32_t geo_count = 0;          ///< 位置来自 position_geo 换算的对象数
    /// 首个非地形对象 (传感器瞄准目标; 无则 nullptr)
    const SceneObjectDesc* primaryTarget(const std::string& terrain_ref) const;
    /// 按 object_id 查找对象 (传感器平台绑定; 无则 nullptr)
    const SceneObjectDesc* findObject(const std::string& object_id) const;
};

/// 场景数据源抽象 (设计文档 §3 SceneGeometry "数据源唯一")。
/// 实现一: JsonSceneDataSource (scenario.json 静态驱动);
/// 未来: 仿真运行态源 (StateRingBuffer 实时位姿/温度场)。
class SceneDataSource {
public:
    virtual ~SceneDataSource() = default;
    struct Result {
        bool ok = false;
        std::string error;
    };
    /// 解析场景 (纯 CPU, 无 GPU/窗口依赖)
    virtual Result load() = 0;
    virtual const SceneData& data() const = 0;
};

/// JSON 场景数据源 (workspace/scenes/*.scenario.json, §14.3 schema)。
/// mesh_path 按 依次解析: 原样(CWD) / 场景文件目录 / 其上级 / 上两级。
class JsonSceneDataSource : public SceneDataSource {
public:
    explicit JsonSceneDataSource(std::string path);
    Result load() override;
    const SceneData& data() const override { return data_; }
    SceneData& data_mut() { return data_; }   ///< 宿主覆盖 (工况/锚点等) 用可变访问

private:
    std::string path_;
    SceneData data_;
};

}
