#pragma once
// Shared sensor configuration. The publisher does not depend on scene geometry.
#include <glm/vec3.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace rockyenv::sensor {
/// 扫描机构配置 (sensors.sensor_list[].scan, §7.2 指向时序;
/// B1 只解析存档, GimbalModel 消费见 B7)。
struct ScanSpec {
    std::string mode = "fixed";          ///< fixed|raster|sector|circular|rosette|conical|spiral|slaved
    double az_center = 0.0;              ///< 扫描中心方位 (°, 机体系)
    double el_center = 0.0;              ///< 扫描中心俯仰 (°)
    double az_extent = 0.0;              ///< 方位扫描范围 (°)
    double el_extent = 0.0;              ///< 俯仰扫描范围 (°)
    double az_rate = 0.0;                ///< 方位扫描速率 (°/s; circular 为 rpm)
    double el_rate = 0.0;                ///< 俯仰扫描速率 (°/s)
    std::string target_ref;              ///< slaved 指向目标 (objects[].object_id)
};

/// 传感器描述 (sensors.sensor_list[] 元素的渲染投影, §14.3)。
/// 新 schema (frame/profile/stages/scan) 与旧字段 (type/band/tx_params/
/// aperture/signal_params) 双兼容: 新字段缺省时按 A1 同规则推导。
struct SensorDesc {
    int sensor_id = 0;
    std::string name;                    ///< 显式名; 缺省 "sensor_<id>"
    std::string type;                    ///< 原始类型: radar|sar|ir|vis|laser
    std::string band;                    ///< 原始波段: X / MWIR / ...
    std::string role;                    ///< search | guidance
    std::string platform;                ///< platform_object → objects[].object_id
    std::string faction;                 ///< 随平台归属解析 (未绑定则空)
    // ---- frame (§14.3) ----
    std::string frame_kind;              ///< VIS|SWIR|MWIR|LWIR|RADAR (空=未映射, 如 laser)
    double lambda_min = 0.0;             ///< (m); 0 = 按 kind 推导
    double lambda_max = 0.0;
    uint32_t res_w = 640, res_h = 512;
    double fov_deg = 0.0;                ///< 水平视场; 0 = 回退 aperture.fov_horizontal
    double rate_hz = 0.0;                ///< 成像帧率 / 雷达 PRF; 0 = 按 kind 推导
    // ---- profile.optics / detector / electronics (SensorApi.h 同名映射) ----
    double f_number = 4.0, transmission = 0.85, psf_sigma_px = 0.9, vignetting = 0.15;
    double pixel_pitch_um = 15.0, qe = 0.7, integration_ms = 8.0;
    double netd_mk = 50.0, well_ke = 20000.0, read_noise_e = 80.0;
    uint32_t bits = 14;
    double agc_low_pct = 0.002, agc_high_pct = 0.998, gamma = 1.0;
    // ---- aperture (指向初值, 机体系; §7.2 scan 的起始中心) ----
    glm::dvec3 aperture_offset{0.0, 0.0, 0.0}; ///< 平台机体系安装偏移 (m)
    glm::dvec3 direction{0.0, 0.0, -1.0};      ///< 初始指向 (机体系)
    double fov_h = 0.0, fov_v = 0.0;           ///< 旧 aperture FOV (°)
    double az_deg = 0.0, el_deg = 0.0;         ///< 角度形式初值 (°)
    double range_m = 8000.0;
    // ---- tx_params / 雷达参数 (B6 回波链) ----
    double power = 1000.0;
    double beam_width = 0.05;            ///< (rad)
    double wavelength = 0.03;            ///< (m)
    double pulse_rate = 1000.0;          ///< PRF (Hz)
    double duty_cycle = 0.05;
    uint32_t cpi_pulses = 128;           ///< 一帧 CPI 脉冲数 (B4 相干帧节拍)
    // ---- 发布级 (B5 分发时序) ----
    std::vector<std::string> stages;     ///< scene/pupil/focal/raw/image 或雷达五段
    ScanSpec scan;                       ///< §7.2 扫描机构
};

/// Parse the same sensor contract used by the viewer, without loading geometry.
std::vector<SensorDesc> parseSensorDescriptions(const std::string& scenario_json);

} // namespace rockyenv::sensor
