/// @file SceneSource.cpp —— 场景数据源: JSON 解析 (nlohmann 单头) + WGS84/ENU 换算
///            (GeoFrame 纯数学) + 热场景图构建 (binding0 pos + binding1 props)。
///
/// schema 对齐 docs/design_3d_sensor_rendering.md §14.3:
///   objects[]{object_id, mesh_path, face_count, type, faction,
///             platform{faction/type/position_geo},
///             physics.initial_position (ENU 直读, 既有字段),
///             face_groups[]{group_id, face_range, lwir_params{base_temp[K], emissivity}},
///             thermal{base_temp_k, parts[]{temp_k, emissivity, face_group}}}
///   geo_anchor{lat, lon, alt, heading_deg} (顶层, ENU 原点)
#include "rocky_env/SensorScenario.h"
#include "rocky_env/SensorApi.h"
#include <simcore/NativeGeodesy.h>
#include <simcore/Orientation.h>
#include "SceneSchema.h"        // P1: 场景 JSON 字段校验 (轻量, 随 nlohmann)

#include <nlohmann/json.hpp>



#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <utility>

namespace rockyenv {
namespace sensor {

// ===========================================================================
// 工具
// ===========================================================================
namespace {

/// JSON 多候选键取值 (base_temp_k / base_temp 等新旧字段兼容)
template <typename T>
T pick(const nlohmann::json& o, std::initializer_list<const char*> keys, T def) {
    if (!o.is_object()) return def;
    for (auto* k : keys)
        if (o.contains(k) && !o.at(k).is_null()) {
            try { return o.at(k).get<T>(); } catch (...) { return def; }
        }
    return def;
}

/// mesh_path 解析: 原样(CWD) / 场景文件目录 / 其上级 / 上两级。
/// 命中即返回; 未命中原样交回 (loader 报告失败 → 程序化盒体回退)。
std::string resolveMeshPath(const std::string& scenario_path, const std::string& ref) {
    namespace fs = std::filesystem;
    if (ref.empty()) return ref;
    const fs::path p(ref);
    std::error_code ec;
    if (p.is_absolute()) return ref;
    const fs::path dir = fs::path(scenario_path).parent_path();
    const fs::path cands[] = {fs::path(ref), dir / ref, dir / ".." / ref, dir / ".." / ".." / ref};
    for (const auto& c : cands) {
        if (fs::exists(c, ec)) {
            auto canon = fs::weakly_canonical(c, ec);
            return ec ? c.string() : canon.string();
        }
    }
    return ref;
}

/// WGS84 大地坐标 → 锚点 ENU 局部坐标 (米; X=East, Y=Up, Z=-North, GeoFrame 约定)。
/// 纯解析变换, 不依赖 rocky 运行时。
glm::dvec3 geoToEnu(const GeoAnchorSpec& a, double lat_deg, double lon_deg, double alt_m) {
    using namespace simcore::geo;using namespace simcore::geo::nativegeo;
    GeoAnchor anchor;
    anchor.lat_deg = a.lat_deg; anchor.lon_deg = a.lon_deg;
    anchor.alt_m = a.alt_m; anchor.heading_deg = a.heading_deg;
    const auto world = geodeticToECEF(lat_deg, lon_deg, alt_m);
    return ecefToLocal(anchor, world);
}

// ---------------------------------------------------------------------------
// sensor_list 解析辅助 (§14.3; 与场景设计器 A1 推导规则一致)
// ---------------------------------------------------------------------------
/// frame_kind 推导: radar/sar→RADAR, vis→VIS, ir 按 band (缺省 MWIR), laser 未映射
std::string deriveFrameKind(const std::string& type, const std::string& band) {
    if (type == "radar" || type == "sar") return "RADAR";
    if (type == "vis") return "VIS";
    if (type == "ir") {
        if (band == "SWIR" || band == "LWIR" || band == "VIS") return band;
        return "MWIR";
    }
    return {};
}

/// λ 范围推导: RADAR=载波单点; 成像=BandSpec 规范范围 (SensorApi 单一真值源)
void deriveLambda(const std::string& kind, double wavelength, double& lo, double& hi) {
    if (lo > 0.0 && hi > 0.0) return;
    if (kind == "RADAR") {
        if (wavelength > 0.0) lo = hi = wavelength;
        return;
    }
    BandType bt = BandType::MWIR;
    if (kind == "VIS")       bt = BandType::TV;
    else if (kind == "SWIR") bt = BandType::SWIR;
    else if (kind == "LWIR") bt = BandType::LWIR;
    const BandSpec b = BandSpec::make(bt);
    lo = b.lambda_min;
    hi = b.lambda_max;
}

/// 机体系 az/el (°) → 单位指向 (场景设计器写回同公式: X=East 前向约定)
glm::dvec3 azElToDir(double az_deg, double el_deg) {
    const double azr = az_deg * M_PI / 180.0, elr = el_deg * M_PI / 180.0;
    return glm::dvec3(std::sin(azr) * std::cos(elr), std::sin(elr), std::cos(azr) * std::cos(elr));
}

/// sensors.sensor_list[] → SensorDesc (新旧 schema 双兼容, 新字段优先)
void parseSensorList(SceneData& data, const nlohmann::json& j) {
    if (!j.contains("sensors") || !j.at("sensors").is_object()) return;
    const auto& sensors = j.at("sensors");
    if (!sensors.contains("sensor_list") || !sensors.at("sensor_list").is_array()) return;

    for (const auto& sj : sensors.at("sensor_list")) {
        SensorDesc s;
        s.sensor_id = pick<int>(sj, {"sensor_id"}, int(data.sensors.size() + 1));
        s.type = sj.value("type", std::string());
        s.band = sj.value("band", std::string());
        s.role = sj.value("role", std::string("search"));
        s.platform = pick<std::string>(sj, {"platform_object", "platform"}, std::string());
        if (const SceneObjectDesc* plat = data.findObject(s.platform))
            s.faction = plat->faction;

        // tx_params (雷达/载波参数, B6)
        if (sj.contains("tx_params")) {
            const auto& tx = sj.at("tx_params");
            s.power      = pick<double>(tx, {"power"}, s.power);
            s.beam_width = pick<double>(tx, {"beam_width"}, s.beam_width);
            s.wavelength = pick<double>(tx, {"wavelength", "wavelength_m"}, s.wavelength);
            s.pulse_rate = pick<double>(tx, {"pulse_rate", "prf_hz"}, s.pulse_rate);
            s.duty_cycle = pick<double>(tx, {"duty_cycle"}, s.duty_cycle);
            s.cpi_pulses = uint32_t(std::max(1, pick<int>(tx, {"cpi_pulses", "cpi"}, int(s.cpi_pulses))));
        }

        // aperture: position_offset (新) / position (旧) + direction / az+el
        if (sj.contains("aperture")) {
            const auto& ap = sj.at("aperture");
            const nlohmann::json* off = nullptr;
            if (ap.contains("position_offset")) off = &ap.at("position_offset");
            else if (ap.contains("position"))   off = &ap.at("position");
            if (off && off->is_array() && off->size() >= 3) {
                try {
                    s.aperture_offset = glm::dvec3(off->at(0).get<double>(),
                                                   off->at(1).get<double>(),
                                                   off->at(2).get<double>());
                } catch (...) {}
            }
            s.fov_h   = pick<double>(ap, {"fov_horizontal"}, 0.0);
            s.fov_v   = pick<double>(ap, {"fov_vertical"}, 0.0);
            s.az_deg  = pick<double>(ap, {"azimuth_deg"}, 0.0);
            s.el_deg  = pick<double>(ap, {"elevation_deg"}, 0.0);
            s.range_m = pick<double>(ap, {"range_m"}, s.range_m);
            bool has_dir = false;
            if (ap.contains("direction") && ap.at("direction").is_array() &&
                ap.at("direction").size() >= 3) {
                try {
                    s.direction = glm::dvec3(ap.at("direction").at(0).get<double>(),
                                             ap.at("direction").at(1).get<double>(),
                                             ap.at("direction").at(2).get<double>());
                    has_dir = true;
                } catch (...) {}
            }
            if (!has_dir && (s.az_deg != 0.0 || s.el_deg != 0.0))
                s.direction = azElToDir(s.az_deg, s.el_deg);
        }

        // 旧 signal_params: integration_time (s) → 积分毫秒 (rate_hz 推导兜底)
        double old_integration_ms = 0.0;
        if (sj.contains("signal_params")) {
            old_integration_ms =
                pick<double>(sj.at("signal_params"), {"integration_time", "integration_time_s"}, 0.0)
                * 1000.0;
            if(sj.at("signal_params").contains("integration_time") || sj.at("signal_params").contains("integration_time_s"))
                s.integration_ms=old_integration_ms;
            s.netd_mk=pick<double>(sj.at("signal_params"),{"netd"},s.netd_mk*.001)*1000.;
        }

        // frame (新 schema; 缺省按 kind 推导)
        if (sj.contains("frame")) {
            const auto& fr = sj.at("frame");
            s.frame_kind = pick<std::string>(fr, {"kind"}, std::string());
            s.lambda_min = pick<double>(fr, {"lambda_min"}, 0.0);
            s.lambda_max = pick<double>(fr, {"lambda_max"}, 0.0);
            if (fr.contains("resolution") && fr.at("resolution").is_object()) {
                s.res_w = uint32_t(pick<int>(fr.at("resolution"), {"width"}, int(s.res_w)));
                s.res_h = uint32_t(pick<int>(fr.at("resolution"), {"height"}, int(s.res_h)));
            }
            s.fov_deg = pick<double>(fr, {"fov_deg"}, 0.0);
            s.rate_hz = pick<double>(fr, {"rate_hz"}, 0.0);
            s.cpi_pulses = pick<uint32_t>(fr, {"cpi_pulses"}, s.cpi_pulses);
        }
        if (s.frame_kind.empty())
            s.frame_kind = deriveFrameKind(s.type, s.band);
        deriveLambda(s.frame_kind, s.wavelength, s.lambda_min, s.lambda_max);
        if (s.fov_deg <= 0.0) s.fov_deg = s.fov_h;
        if (s.rate_hz <= 0.0) {
            if (s.frame_kind == "RADAR") s.rate_hz = s.pulse_rate;
            else if (old_integration_ms > 0.0) s.rate_hz = 1000.0 / old_integration_ms;
        }

        // profile 三组 (同名映射 SensorApi.h; 缺省保留 SensorApi 默认值)
        if (sj.contains("profile")) {
            const auto& pj = sj.at("profile");
            if (pj.contains("optics")) {
                const auto& o = pj.at("optics");
                s.f_number     = pick<double>(o, {"f_number"}, s.f_number);
                s.transmission = pick<double>(o, {"transmission"}, s.transmission);
                s.psf_sigma_px = pick<double>(o, {"psf_sigma_px"}, s.psf_sigma_px);
                s.vignetting   = pick<double>(o, {"vignetting"}, s.vignetting);
            }
            if (pj.contains("detector")) {
                const auto& o = pj.at("detector");
                s.pixel_pitch_um = pick<double>(o, {"pixel_pitch_um"}, s.pixel_pitch_um);
                s.qe             = pick<double>(o, {"qe"}, s.qe);
                s.integration_ms = pick<double>(o, {"integration_ms"}, s.integration_ms);
                s.netd_mk        = pick<double>(o, {"netd_mk"}, s.netd_mk);
                s.well_ke        = pick<double>(o, {"well_ke"}, s.well_ke);
                s.read_noise_e   = pick<double>(o, {"read_noise_e"}, s.read_noise_e);
                s.bits           = uint32_t(pick<int>(o, {"bits"}, int(s.bits)));
            }
            if (pj.contains("electronics")) {
                const auto& o = pj.at("electronics");
                s.agc_low_pct  = pick<double>(o, {"agc_low_pct"}, s.agc_low_pct);
                s.agc_high_pct = pick<double>(o, {"agc_high_pct"}, s.agc_high_pct);
                s.gamma        = pick<double>(o, {"gamma"}, s.gamma);
            }
        }

        // 发布级: RADAR→radar_stages_publish, 其余→stages (互为兜底)
        auto readStages = [&](const char* key, std::vector<std::string>& out) {
            if (sj.contains(key) && sj.at(key).is_array())
                for (const auto& st : sj.at(key))
                    try { out.push_back(st.get<std::string>()); } catch (...) {}
        };
        std::vector<std::string> img_st, rdr_st;
        readStages("stages", img_st);
        readStages("radar_stages_publish", rdr_st);
        s.stages = (s.frame_kind == "RADAR") ? (rdr_st.empty() ? img_st : rdr_st)
                                             : (img_st.empty() ? rdr_st : img_st);

        // scan (§7.2 指向时序; B7 GimbalModel 消费)
        if (sj.contains("scan")) {
            const auto& sc = sj.at("scan");
            s.scan.mode       = pick<std::string>(sc, {"mode"}, std::string("fixed"));
            s.scan.az_center  = pick<double>(sc, {"az_center"}, s.az_deg);
            s.scan.el_center  = pick<double>(sc, {"el_center"}, s.el_deg);
            s.scan.az_extent  = pick<double>(sc, {"az_extent"}, 0.0);
            s.scan.el_extent  = pick<double>(sc, {"el_extent"}, 0.0);
            s.scan.az_rate    = pick<double>(sc, {"az_rate"}, 0.0);
            s.scan.el_rate    = pick<double>(sc, {"el_rate"}, 0.0);
            s.scan.target_ref = pick<std::string>(sc, {"target_ref"}, std::string());
        }

        if (s.name.empty())
            s.name = "sensor_" + std::to_string(s.sensor_id > 0 ? s.sensor_id
                                                                : int(data.sensors.size()) + 1);
        data.sensors.push_back(std::move(s));
    }
}

} // namespace

std::vector<SensorDesc> parseSensorDescriptions(const std::string& text) {
    SceneData data;
    parseSensorList(data,nlohmann::json::parse(text));
    return data.sensors;
}

// ===========================================================================
// SceneData
// ===========================================================================
const SceneObjectDesc* SceneData::primaryTarget(const std::string& terrain_ref) const {
    for (const auto& o : objects)
        if (!o.isTerrain(terrain_ref)) return &o;
    return nullptr;
}

const SceneObjectDesc* SceneData::findObject(const std::string& object_id) const {
    for (const auto& o : objects)
        if (o.object_id == object_id) return &o;
    return nullptr;
}

// ===========================================================================
// JsonSceneDataSource
// ===========================================================================
JsonSceneDataSource::JsonSceneDataSource(std::string path) : path_(std::move(path)) {}

SceneDataSource::Result JsonSceneDataSource::load() {
    data_ = SceneData{};
    std::ifstream in(path_);
    if (!in) return {false, "无法打开场景文件: " + path_};

    nlohmann::json j;
    try {
        in >> j;
    } catch (const std::exception& e) {
        return {false, "JSON 解析失败: " + std::string(e.what())};
    }
    // P1 工程化: schema 校验 (字段存在性/类型/物理范围), 发现问题仅警告不回退
    scene_schema::validateScenario(j, path_.c_str());

    data_.scene_name = j.value("scenario_name", std::string());
    data_.terrain_ref = j.value("terrain_ref", std::string());
    // terrain_ref 与 objects[].mesh_path 用同一解析规则 (绝对路径) ——
    // isTerrain() 依赖两者一致比较, 地面温度取 terrain 对象首面组。
    if (!data_.terrain_ref.empty())
        data_.terrain_ref = resolveMeshPath(path_, data_.terrain_ref);

    // ---- geo_anchor (ENU 原点; 缺省时回退首个 position_geo) ----
    if (j.contains("geo_anchor")) {
        const auto& a = j.at("geo_anchor");
        data_.anchor.lat_deg = pick<double>(a, {"lat", "lat_deg"}, 0.0);
        data_.anchor.lon_deg = pick<double>(a, {"lon", "lon_deg"}, 0.0);
        data_.anchor.alt_m = pick<double>(a, {"alt", "alt_m", "elev"}, 0.0);
        data_.anchor.heading_deg = pick<double>(a, {"heading_deg"}, 0.0);
        data_.anchor.valid = true;
    }

    // ---- ocean (批次3: 海面场景声明; OceanProvider/海面真值消费) ----
    if (j.contains("ocean") && j.at("ocean").is_object()) {
        const auto& oc = j.at("ocean");
        data_.ocean.enabled = oc.value("enabled", false);
        data_.ocean.sea_temp_k = float(pick<double>(oc, {"sea_temp_k", "temp_k"}, 291.0));
        data_.ocean.sea_level = float(pick<double>(oc, {"sea_level"}, 0.0));
        data_.ocean.extent = float(pick<double>(oc, {"extent", "size"}, 0.0));
        if (oc.contains("fft_patch_size")) {
            if (!oc.at("fft_patch_size").is_number())
                return {false, "ocean.fft_patch_size must be a finite positive number of metres"};
            data_.ocean.fft_patch_size = oc.at("fft_patch_size").get<float>();
            if (!std::isfinite(data_.ocean.fft_patch_size) || data_.ocean.fft_patch_size <= 0.0f)
                return {false, "ocean.fft_patch_size must be a finite positive number of metres"};
        }
    }

    // ---- objects[] ----
    if (j.contains("objects") && j.at("objects").is_array()) {
        for (const auto& oj : j.at("objects")) {
            SceneObjectDesc o;
            o.object_id = oj.value("object_id", std::string());
            o.mesh_path = oj.value("mesh_path", std::string());
            o.face_count = pick<uint32_t>(oj, {"face_count"}, 0u);
            o.type = oj.value("type", std::string());
            o.faction = oj.value("faction", std::string());
            o.scale=oj.value("scale",1.0);
            if (!std::isfinite(o.scale) || o.scale<=0) throw std::invalid_argument("invalid scene object scale");
            if (oj.contains("physics") && oj["physics"].contains("initial_rotation_deg")) {
                const auto& r=oj["physics"]["initial_rotation_deg"];
                if (!r.is_array() || r.size()!=3) throw std::invalid_argument("invalid scene object rotation");
                o.rotation_deg={r[0].get<double>(),r[1].get<double>(),r[2].get<double>()};
                simcore::bodyHeading(o.rotation_deg.y,o.rotation_deg.x,o.rotation_deg.z);
            }

            // platform (§14.3 增补): 归属/类型优先, position_geo → ENU
            if (oj.contains("platform")) {
                const auto& pj = oj.at("platform");
                o.faction = pj.value("faction", o.faction);
                o.type = pj.value("type", o.type);
                if (pj.contains("position_geo")) {
                    const auto& g = pj.at("position_geo");
                    const double lat = pick<double>(g, {"lat", "lat_deg"}, 0.0);
                    const double lon = pick<double>(g, {"lon", "lon_deg"}, 0.0);
                    const double alt = pick<double>(g, {"elev", "alt", "alt_m"}, 0.0);
                    if (data_.anchor.valid) {
                        o.position_enu = geoToEnu(data_.anchor, lat, lon, alt);
                        o.from_geo = true;
                        ++data_.geo_count;
                    }
                }
            }

            // 位置兜底: physics.initial_position (ENU 直读, 既有 schema)
            if (!o.from_geo && oj.contains("physics") && oj.at("physics").contains("initial_position")) {
                const auto& p = oj.at("physics").at("initial_position");
                if (p.is_array() && p.size() >= 3)
                    o.position_enu = glm::dvec3(p.at(0).get<double>(), p.at(1).get<double>(),
                                                p.at(2).get<double>());
            }

            // 热属性: face_groups (既有) + thermal.parts (§14.3 覆盖)
            if (oj.contains("face_groups") && oj.at("face_groups").is_array()) {
                for (const auto& fg : oj.at("face_groups")) {
                    ThermalGroup g;
                    g.group_id = fg.value("group_id", std::string());
                    if (fg.contains("face_range") && fg.at("face_range").is_array() &&
                        fg.at("face_range").size() >= 2) {
                        g.face_begin = fg.at("face_range").at(0).get<uint32_t>();
                        g.face_end = fg.at("face_range").at(1).get<uint32_t>();
                    }
                    if (fg.contains("lwir_params")) {
                        const auto& lw = fg.at("lwir_params");
                        g.temp_k = float(pick<double>(lw, {"base_temp_k", "base_temp"}, double(g.temp_k)));
                        g.emissivity = float(pick<double>(lw, {"emissivity"}, double(g.emissivity)));
                        // 谱批次: 分波段发射率 (缺省 0 → 打包时回退单值 emissivity)
                        g.radar.eps_mwir = float(pick<double>(lw, {"emissivity_mwir"}, double(g.radar.eps_mwir)));
                        g.radar.eps_lwir = float(pick<double>(lw, {"emissivity_lwir"}, double(g.radar.eps_lwir)));
                    }
                    // 谱批次: 反照率 reflectance{tv,swir} + 镜面 specular{strength,roughness}
                    // (缺省 → Kirchhoff ρ=1-ε / 朗伯, 旧场景 JSON 零配置兼容)
                    if (fg.contains("reflectance") && fg.at("reflectance").is_object()) {
                        const auto& rf = fg.at("reflectance");
                        g.radar.rho_tv = float(pick<double>(rf, {"tv"}, double(g.radar.rho_tv)));
                        g.radar.rho_swir = float(pick<double>(rf, {"swir"}, double(g.radar.rho_swir)));
                    }
                    if (fg.contains("specular") && fg.at("specular").is_object()) {
                        const auto& sp = fg.at("specular");
                        g.radar.spec_strength = float(pick<double>(sp, {"strength"}, double(g.radar.spec_strength)));
                        g.radar.spec_roughness = float(pick<double>(sp, {"roughness"}, double(g.radar.spec_roughness)));
                    }
                    // radar_x_params (B2): rcs_lut_id / 复介电常数 / 地形 sigma0
                    if (fg.contains("radar_x_params") && fg.at("radar_x_params").is_object()) {
                        const auto& rx = fg.at("radar_x_params");
                        g.radar.rcs_lut_id = pick<int>(rx, {"rcs_lut_id"}, g.radar.rcs_lut_id);
                        g.radar.dielectric_real = float(pick<double>(rx, {"dielectric_real"}, double(g.radar.dielectric_real)));
                        g.radar.dielectric_imag = float(pick<double>(rx, {"dielectric_imag"}, double(g.radar.dielectric_imag)));
                        g.radar.sigma0_db = float(pick<double>(rx, {"sigma0_db"}, double(g.radar.sigma0_db)));
                        g.radar.surface_rough = float(pick<double>(rx, {"surface_rough"}, double(g.radar.surface_rough)));
                        g.radar.dielectric_model = pick<int>(rx, {"dielectric_model"}, g.radar.dielectric_model);   // 批次4: 0/1/2/3
                    }
                    o.thermal_groups.push_back(std::move(g));
                }
            }
            if (oj.contains("thermal")) {
                const auto& tj = oj.at("thermal");
                o.fallback_temp_k = float(pick<double>(tj, {"base_temp_k", "base_temp"},
                                                       double(o.fallback_temp_k)));
                if (tj.contains("parts") && tj.at("parts").is_array()) {
                    for (const auto& part : tj.at("parts")) {
                        const std::string name = part.value("face_group", std::string());
                        for (auto& g : o.thermal_groups) {
                            if (g.group_id != name) continue;
                            g.temp_k = float(pick<double>(part, {"temp_k", "base_temp_k"}, double(g.temp_k)));
                            g.emissivity = float(pick<double>(part, {"emissivity"}, double(g.emissivity)));
                            g.part_override = true;   // P4: part 命中标记
                        }
                    }
                }
                // P4 工况倍率表 (设计器 A2 写盘格式: JSON 对象 {"名": 系数})
                if (tj.contains("states") && tj.at("states").is_object()) {
                    for (auto it = tj.at("states").begin(); it != tj.at("states").end(); ++it) {
                        if (it.value().is_number())
                            o.thermal_states[it.key()] = float(it.value().get<double>());
                    }
                }
            }
            // 谱批次: 单值 ε 镜像进材质 (parts 覆盖后同步 —— Kirchhoff 推导基准)
            for (auto& g : o.thermal_groups) g.radar.emissivity = g.emissivity;
            o.fallback_radar.emissivity = o.fallback_emissivity;

            if (!o.mesh_path.empty()) {
                o.mesh_path = resolveMeshPath(path_, o.mesh_path);
                ++data_.mesh_count;
            }
            data_.objects.push_back(std::move(o));
        }
    }

    // geo_anchor 缺省但对象带 position_geo → 首个作为锚点 (无第二次坐标换算:
    // 其余对象仍用 ENU 直读位置; 锚点仅用于地理标注一致性)
    if (!data_.anchor.valid && !data_.objects.empty()) {
        // 已在对象循环中因 anchor 无效而未换算; 此处保留 valid=false,
        // 场景以 ENU 直读坐标运行 (既有场景 JSON 的工作方式)。
    }

    // ---- sensors.sensor_list (§14.3, B1 场景驱动设备注册) ----
    parseSensorList(data_, j);

    // ---- P4: 顶层缺省工况名 (CLI --thermal-state 优先于该值, sensor_viewer 决定) ----
    if (j.contains("thermal_state") && j.at("thermal_state").is_string())
        data_.default_thermal_state = j.at("thermal_state").get<std::string>();

    // ---- 地面材质: 顶层 ground{temp_k,emissivity} 为缺省, terrain 对象
    //      首面组命中时覆盖 (JSON 同名映射; 范围随对象分布自适应) ----
    if (j.contains("ground") && j.at("ground").is_object()) {
        const auto& gj = j.at("ground");
        data_.ground.temp_k = float(pick<double>(gj, {"temp_k", "base_temp_k"}, double(data_.ground.temp_k)));
        data_.ground.emissivity = float(pick<double>(gj, {"emissivity"}, double(data_.ground.emissivity)));
    }
    for (const auto& o : data_.objects) {
        if (o.isTerrain(data_.terrain_ref) && !o.thermal_groups.empty()) {
            data_.ground.temp_k = o.thermal_groups.front().temp_k;
            data_.ground.emissivity = o.thermal_groups.front().emissivity;
            data_.ground.radar = o.thermal_groups.front().radar;   // sigma0_db/surface_rough (B2)
            data_.ground.radar.emissivity = data_.ground.emissivity;   // 谱批次: ε 镜像同步
            break;
        }
    }

    return {true, {}};
}

}
}
