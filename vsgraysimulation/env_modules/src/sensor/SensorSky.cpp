#include <rocky_env/SensorSky.h>
#include <rocky_env/SensorApi.h>

namespace rockyenv::sensor {
bool sampleSkyBand(const SkyConditions& state,double lambda_min_m,double lambda_max_m,
                   double view_el_deg,double& L_sky,double& sigma,double& esun) {
    constexpr float kPi = 3.14159265358979323846f;
    if(!std::isfinite(state.sunElevationDegrees)||!std::isfinite(state.daylight)||
       !std::isfinite(state.visibilityM))return false;
    if (!std::isfinite(lambda_min_m) || !std::isfinite(lambda_max_m) ||
        lambda_min_m <= 0 || lambda_max_m <= lambda_min_m || !std::isfinite(view_el_deg)) return false;
    namespace ns = rockyenv::sensor;
    const ns::BandSpec band = ns::bandSpecFromLambda(lambda_min_m, lambda_max_m);
    const ns::EnvAnswer base = ns::clearSkyEnv(band, false);   // 昼间晴空基线
    // 气团: 1/sin(el); 仰角 <0 按地平封顶 (sin→0.03 → 33, clamp 至 10)
    auto airmass = [](double el_deg) {
        const double s = std::sin(el_deg * kPi / 180.0);
        return std::clamp(1.0 / std::max(s, 0.03), 1.0, 10.0);
    };
    const double am = airmass(view_el_deg);
    const double isDay = std::clamp(double(state.daylight), 0.0, 1.0);
    // σ: 分子基线 + 气溶胶 (λc, 能见度与 AtmosphereState 渲染侧同源)
    const double lcUm = 0.5 * (lambda_min_m + lambda_max_m) * 1e6;
    sigma = base.sigma_per_km + ns::aerosolSigma(double(state.visibilityM), lcUm);
    L_sky = 0.0;
    bool esunDone = false;   // 第九轮逐谱路径自带 esun (跳过尾部平坦式)
    switch (band.type) {
        case ns::BandType::TV:
        case ns::BandType::SWIR: {
            // 太阳散射昼门控 (公式与 EnvPhysicsService 昼因子一致, 天顶=基线)
            // SWIR 夜门控 1e-4 (9.6-② 修复配套): 白天基线改太阳散射标定
            // 0.25 (旧热发射式≈0) 后, 夜门控按旧有效值回标 ——
            // 0.25×1e-4 = 旧 5e-4×0.05, 夜间天空行为逐位不变。
            const double gate = (band.type == ns::BandType::TV)
                              ? (0.02 + 0.98 * isDay)
                              : (1.0e-4 + (1.0 - 1.0e-4) * isDay);
            L_sky = base.sky_radiance * gate * (0.5 + 0.5 * am);
            break;
        }
        case ns::BandType::MWIR:
        case ns::BandType::LWIR: {
            // 大气柱热发射: 有效柱温取基线构造值, 天顶发射率由晴空基线反解
            const double tAtm = (band.type == ns::BandType::MWIR) ? 250.0 : 263.0;
            // ---- 第九轮 IR 逐谱 LUT 路径 (默认; VSIM_IR_SPECTRAL=0 →
            //      旧平坦标量逐位回归) ----
            //   L_sky(am) = (1/π)·Σ emitW_i·(1-exp(-(τw+τa·G_i)·am))
            //   基线自洽: τw 由天顶带平均发射率 eps0 反解 (spectralTauW 二分,
            //   天顶 L_sky = eps0·M_S/π = 晴空基线) —— 地平 (am↑) 吸收带
            //   (MWIR CO2 4.3μm / LWIR O3 9.6μm+水汽翼) 先饱和趋柱温黑体,
            //   窗口缓升 → 天顶-地平梯度结构真实 (旧式带平均灰体无此结构)。
            //   esun 逐谱: Σ sunW_i·exp(-τa·G_i·am_sun) —— 太阳斜程在吸收
            //   带内被选择性吸收 (τw 窗口部分仍由 σ 标量承担, 与旧式一致)。
            if (ns::irSpectralOn()) {
                const ns::SpectralSkyLut& sc = ns::spectralSkyLut(band.type, tAtm);
                if (sc.ready && sc.emitS > 0.0) {
                    const double eps0 = std::clamp(base.sky_radiance * kPi / sc.emitS,
                                                   0.0, 0.999);
                    const double tauW = ns::spectralTauW(band.type, eps0);
                    for (int i = 0; i <= 128; ++i)
                        L_sky += sc.emitW[i] *
                                 (1.0 - std::exp(-(tauW + sc.tauA * sc.shape[i]) * am));
                    L_sky /= kPi;
                    const double amSun = airmass(double(state.sunElevationDegrees));
                    double sInt = 0.0;
                    for (int i = 0; i <= 128; ++i)
                        sInt += sc.sunW[i] * std::exp(-sc.tauA * sc.shape[i] * amSun);
                    esun = sInt * 2.164e-5 * std::exp(-sigma * amSun);
                    esunDone = true;
                }
            }
            if (!esunDone) {
                const double mBand = ns::bandExitance(lambda_min_m, lambda_max_m, tAtm);
                if (mBand > 0.0) {
                    const double eps0 = std::clamp(base.sky_radiance * kPi / mBand, 0.0, 0.999);
                    const double tau0 = -std::log(std::max(1.0 - eps0, 1.0e-6));
                    L_sky = (1.0 - std::exp(-tau0 * am)) * mBand / kPi;
                }
            }
            break;
        }
    }
    // 太阳直射: TOA 波段积分 × 斜程透过 (海平面 σ × 气团; 夜间仰角<0 → 封顶 10)
    // (R_sun/AU)² = (6.96e8/1.496e11)² ≈ 2.164e-5, 全谱 TOA ≈ 1361 W/m² 量级
    // (第九轮: MWIR/LWIR 逐谱路径已在 case 内计算, 跳过此处平坦式)
    if (!esunDone) {
        constexpr double rSunAu2 = 2.164e-5;
        esun = ns::bandExitance(lambda_min_m, lambda_max_m, 5778.0) * rSunAu2 *
               std::exp(-sigma * airmass(double(state.sunElevationDegrees)));
    }
    return true;
}
}
