#pragma once
#include <array>
#include <cstdint>
namespace rockyenv::sensor {
struct RadarMaterial {
    int rcs_lut_id = -1;        ///< RCS 查找表编号 (无雷达参数 = -1)
    float dielectric_real = 0.0f;   ///< 复介电常数实部 (锚点值; 模型 1/3 为参考点值)
    float dielectric_imag = 0.0f;   ///< 复介电常数虚部
    float sigma0_db = -20.0f;   ///< 面元后向散射系数 (dB, 地形类面组)
    float surface_rough = 0.5f; ///< 表面粗糙度 [0,1]
    // ---- 批次4: 介电模型 (雷达多频段材质) ----
    /// 0=固定 (JSON 值原样) / 1=海水 Debye 弛豫 (εr(f) 物理式, 锚点值忽略) /
    /// 2=金属 (|Γ|²=1, 反相) / 3=陆地频变锚点 (f_ref=10GHz 幂律缩放)
    int dielectric_model = 0;
    // ---- 谱材质 (批次1): 0/负 = 未指定 → 谱 SSBO 打包时推导 ----
    float emissivity = 0.0f;    ///< 单值发射率镜像 (由 ThermalGroup/Ground 同步;
                                ///< Kirchhoff 推导 ρ_band=1-ε 的基准)
    float rho_tv = -1.0f;       ///< TV 反照率; negative means unspecified, zero is physical
    float rho_swir = -1.0f;
    float eps_mwir = -1.0f;
    float eps_lwir = -1.0f;
    float spec_strength = 0.0f; ///< 镜面强度 (0=朗伯; 水面 1.0 → 太阳耀斑)
    float spec_roughness = 0.5f;///< GGX 粗糙度 (spec_strength>0 时生效)
    bool terrain = false;      ///< Scene ground, independent of scattering material overrides
    // [mode, solar response K, time constant hours, wet cooling K]
    // 0 off, 1 object (+.125 absorption proxy, +.25 vertex heat), 2 land, 3+ subcell land (3 + local palette index).
    std::array<float,4> thermal_surface{};
    // [steady temperature rise K, start s, run time s, time constant s]
    std::array<float,4> thermal_source{};
};
enum class RadarPropagationModel { LegacyRelative, CoherentSurface };

// Directional weight used by the echo shader. Both the receiver and its viewport
// use this exponent, including the legacy model's saturation.
float radarBeamExponent(double halfPowerAngle, RadarPropagationModel model);

/// 雷达链参数 (SensorDesc 同名映射 + CLI 覆盖; Param > 场景 JSON > 默认)。
struct RadarChainParams {
    uint32_t width = 640, height = 512;   ///< 散射体栅格 (G-buffer 像素一一对应)
    double lambda = 0.03;                 ///< 波长 (m)
    double prf = 4000.0;                  ///< PRF (Hz)
    uint32_t cpi_pulses = 128;            ///< CPI 脉冲数 (≤256, 2 的幂)
    double pulse_width_s = 1e-6;          ///< 脉宽 (s)
    double bandwidth_hz = 30e6;           ///< 带宽 (Hz)
    double range_min_m = 0.0;             ///< 距离门起始 (m)
    double range_max_m = 8000.0;          ///< 距离门结束 (m)
    double fov_h_deg = 60.0;              ///< 水平视场 (°, 散射体栅格张角)
    double fov_v_deg = 30.0;              ///< 垂直视场 (°)
    uint32_t n_fast = 512;                ///< 快时间采样数 (2 的幂, FFT)
    double beam_width_rad = 0.05;         ///< 波束轴到半功率点的设定角 (rad)
    double sample_rate_hz = 0.0;          ///< 0 = bandwidth_hz; independent of FFT padding
    double transmit_power_w = 1.0;       ///< power scaling; receiver calibration remains separate
    double receiver_noise_iq_rms = 0.0;  ///< RMS magnitude of the complex receiver noise, in relative signal units
    RadarPropagationModel propagation = RadarPropagationModel::LegacyRelative;
    double one_way_loss_db_per_km = 0.0; ///< Prescribed uniform specific loss, in one-way power dB/km
    double receiver_voltage_gain = 1.0;  ///< Conversion into the configured relative receiver units
    bool terrain_footprint = false;       ///< Optional sparse ground-surface response from the CPI center pulse
};
}
