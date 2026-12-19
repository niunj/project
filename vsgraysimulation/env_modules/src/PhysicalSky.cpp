#include <simcore/NativeGeodesy.h>
#include <rocky_env/PhysicalSky.h>
#include <algorithm>
#include <cmath>
namespace rockyenv::physical {
namespace {

constexpr float kPi = 3.14159265358979323846f;

float sstep(float e0, float e1, float x) {
    float t = std::max(0.0f, std::min(1.0f, (x - e0) / (e1 - e0)));
    return t * t * (3.0f - 2.0f * t);
}

/// Kasten-Young 大气质量 (天顶=1, 地平线≈38)。
float airMass(float elDeg) {
    if (elDeg <= 0.5f) return 40.0f;
    const float h = elDeg + 6.0799f;
    return 1.0f / (std::sin(elDeg * kPi / 180.0f) + 0.50572f * std::pow(h, -1.6364f));
}

/// P1-2: 能见度 → 消光系数 (Beer-Lambert)
/// 能见度 (米) → 消光系数 (每公里)
/// 公式: visibility = -ln(0.02) / extinction → extinction = 3.912 / visibility (km)
float visibilityToExtinction(float visibilityM) {
    const float visKm = std::max(visibilityM / 1000.0f, 0.01f);
    return 3.912f / visKm;  // 每公里消光系数
}

/// P1-1: 云量 → 浊度调整
/// 云量越高, 大气越浑浊 (Mie 散射增加)
float cloudCoverToTurbidity(float baseTurbidity, float cloudCover) {
    // 云量 0→1 对应浊度 1.0→2.5
    return baseTurbidity * (1.0f + cloudCover * 1.5f);
}

/// P1-1: 风速 → 气溶胶调整
/// 高风速卷起更多气溶胶, 增加 Mie 散射
float windSpeedToAerosol(float windSpeed) {
    // 0 m/s → 1.0, 20 m/s → 1.5
    return 1.0f + std::min(windSpeed / 40.0f, 0.5f);
}

}  // namespace

AtmosphereState computeAtmosphere(const SkyBodies& b, float turbidity, float exposure,
                                  const WeatherParams& weather)
{
    AtmosphereState s;
    s.exposure = exposure;
    s.turbidity = turbidity;

    // ---- P1-1: 天气参数调整大气 ----
    // 能见度 → 消光系数 (用于雾/距离衰减)
    const float extinction = visibilityToExtinction(weather.visibility);
    s.extinction_coeff = extinction;  // 新增: 消光系数供着色器使用
    // 能见度透传: AtmosphereState.visibility 是 bandSky 气溶胶 σ 与灰天谱形
    // 权值 κ 的单一真值源 (此前从未赋值, bandSky 恒用默认 10km)。0/负值视为
    // 未提供, 保留默认晴空 10km (与 EnvPhysicsService 的 >0 门控同语义)。
    s.visibility = (weather.visibility > 0.0f) ? weather.visibility : 10000.0f;

    // 云量 → 浊度调整
    const float adjustedTurbidity = cloudCoverToTurbidity(turbidity, weather.cloud_cover);
    s.turbidity = adjustedTurbidity;

    // 风速 → 气溶胶调整
    const float aerosolFactor = windSpeedToAerosol(weather.wind_speed);

    // ---- 太阳直射辐照 (RGB 光谱消光) ----
    // Rayleigh 天顶光学厚度 (Bruneton 系数 × 标高 8500m), 蓝>红;
    // Mie 天顶光学厚度 (灰色, 与浊度成正比)。
    const glm::vec3 odRayleigh(0.0493f, 0.1152f, 0.2814f);
    const float     odMie = 0.020f * std::max(0.2f, adjustedTurbidity) * aerosolFactor;
    const float am = airMass(b.sun.elDeg);

    // 昼因子: 太阳 -2°..6° 平滑; 暮光仍有光, 夜≈0。
    const float day = sstep(-2.0f, 6.0f, b.sun.elDeg);
    const float night = sstep(6.0f, -4.0f, b.sun.elDeg);

    // P1-2: 能见度消光 (大气透过率)
    const float visExtinction = std::exp(-extinction * 0.1f);  // 100m 基准距离

    glm::vec3 T(std::exp(-am * (odRayleigh.x + odMie)) * visExtinction,
                std::exp(-am * (odRayleigh.y + odMie)) * visExtinction,
                std::exp(-am * (odRayleigh.z + odMie)) * visExtinction);
    // 晴午归一化到 ≈1, 暮光随消光自然变红变暗。
    const float kSun = 1.15f;
    s.sun_light = glm::vec3(T.x * kSun * day, T.y * kSun * day, T.z * kSun * day);
    s.sun_dir_enu = b.sun.dirENU;
    s.sun_el_deg = b.sun.elDeg;
    s.sun_az_deg = b.sun.azDeg;
    s.is_day = day;

    // ---- 天空梯度色 (供云/海雾/反射; 也是环境光基准) ----
    // 暖色权重: 太阳越低地平线越红 (-2° 满暖, 12° 以上纯蓝)。
    const float warmT = 1.0f - sstep(-2.0f, 12.0f, b.sun.elDeg);
    const glm::vec3 dayZenith(0.20f, 0.42f, 0.72f);
    const glm::vec3 dayHorizon(0.72f, 0.78f, 0.84f);
    const glm::vec3 duskZenith(0.10f, 0.12f, 0.28f);
    const glm::vec3 duskHorizon(0.95f, 0.45f, 0.25f);
    const glm::vec3 nightSky(0.010f, 0.015f, 0.030f);

    const float skyBright = sstep(-8.0f, 8.0f, b.sun.elDeg);  // 天光昼亮夜灭
    glm::vec3 zenith = glm::vec3(dayZenith.x + (duskZenith.x - dayZenith.x) * warmT,
                                 dayZenith.y + (duskZenith.y - dayZenith.y) * warmT,
                                 dayZenith.z + (duskZenith.z - dayZenith.z) * warmT);
    glm::vec3 horizon = glm::vec3(dayHorizon.x + (duskHorizon.x - dayHorizon.x) * warmT,
                                  dayHorizon.y + (duskHorizon.y - dayHorizon.y) * warmT,
                                  dayHorizon.z + (duskHorizon.z - dayHorizon.z) * warmT);

    // P1-2: 能见度影响天顶/地平线颜色 (低能见度时天空变灰)
    const float visFactor = std::clamp(weather.visibility / 10000.0f, 0.0f, 1.0f);
    const glm::vec3 fogColor(0.7f, 0.75f, 0.8f);  // 雾色 (灰色)
    zenith = glm::vec3(
        zenith.x * visFactor + fogColor.x * (1.0f - visFactor),
        zenith.y * visFactor + fogColor.y * (1.0f - visFactor),
        zenith.z * visFactor + fogColor.z * (1.0f - visFactor)
    );
    horizon = glm::vec3(
        horizon.x * visFactor + fogColor.x * (1.0f - visFactor),
        horizon.y * visFactor + fogColor.y * (1.0f - visFactor),
        horizon.z * visFactor + fogColor.z * (1.0f - visFactor)
    );

    zenith = glm::vec3(zenith.x * (0.3f + 0.7f * skyBright),
                       zenith.y * (0.3f + 0.7f * skyBright),
                       zenith.z * (0.3f + 0.7f * skyBright));
    horizon = glm::vec3(horizon.x * skyBright, horizon.y * skyBright, horizon.z * skyBright);
    // 夜间压到极暗蓝 (星光)。
    s.zenith_color = glm::vec3(zenith.x + nightSky.x * night,
                               zenith.y + nightSky.y * night,
                               zenith.z + nightSky.z * night);
    s.horizon_color = glm::vec3(horizon.x + nightSky.x * night,
                                horizon.y + nightSky.y * night,
                                horizon.z + nightSky.z * night);

    // ---- 环境光: 天光积分近似 (白天); 夜间微量星光 + 月光环境 ----
    const float moonUp = sstep(-2.0f, 6.0f, b.moon.elDeg);
    const float moonBright = 2.5e-6f * b.moonPhase * b.moonPhase * moonUp; // full moon/daylight ratio
    s.moon_dir_enu = b.moon.dirENU;
    s.moon_el_deg = b.moon.elDeg;
    s.moon_phase = b.moonPhase;
    const glm::vec3 moonCool(0.78f, 0.83f, 1.0f);
    s.moon_light = glm::vec3(moonCool.x * moonBright * night,
                             moonCool.y * moonBright * night,
                             moonCool.z * moonBright * night);

    const glm::vec3 ambDay(horizon.x * 0.35f + zenith.x * 0.15f,
                           horizon.y * 0.35f + zenith.y * 0.15f,
                           horizon.z * 0.35f + zenith.z * 0.15f);
    const float ambNight = 1e-5f + moonBright * 0.15f;
    s.ambient_light = glm::vec3(ambDay.x + moonCool.x * ambNight * night,
                                ambDay.y + moonCool.y * ambNight * night,
                                ambDay.z + moonCool.z * ambNight * night);
    return s;
}

bool sampleAtmospherePath(const glm::vec3& sunLight,const glm::dvec3& sunECEF,
                          const glm::dvec3& fromECEF,const glm::dvec3& toECEF,
                          glm::vec3& tau,glm::vec3& pathRadiance,const SunTransmission& lut) {
    const auto delta=toECEF-fromECEF;
    const double distance=glm::length(delta), sunLength=glm::length(sunECEF);
    if(!std::isfinite(distance) || !std::isfinite(sunLength) || sunLength<.5)return false;
    tau={1,1,1}; pathRadiance={0,0,0};
    if(distance<1e-8)return true;
    const auto sun=sunECEF/sunLength;
    const glm::vec3 betaR(5.802e-6f,13.558e-6f,33.1e-6f);
    constexpr float betaM=4.444e-6f;
    const int count=std::clamp(int(std::ceil(std::min(distance/2000.,128.))),8,128);
    glm::dvec3 opticalDepth(0.); double meanHeight=0;
    try {
        for(int i=0;i<count;++i) {
            const auto point=fromECEF+delta*((i+.5)/count);
            const auto geo=simcore::geo::nativegeo::ecefToGeodetic(point.x,point.y,point.z);
            // A path through the solid ellipsoid is occluded, not clear air.
            if(geo.z < -1.) {tau={0,0,0};return true;}
            const double height=std::max(geo.z,0.);meanHeight+=height/count;
            const double rhoR=std::exp(-height/8500.),rhoM=std::exp(-height/1200.);
            for(int channel=0;channel<3;++channel)
                opticalDepth[channel]+=(betaR[channel]*rhoR+betaM*rhoM)*distance/count;
        }
        for(int channel=0;channel<3;++channel)tau[channel]=float(std::exp(-opticalDepth[channel]));
        const auto middle=fromECEF+delta*.5;
        const auto geo=simcore::geo::nativegeo::ecefToGeodetic(middle.x,middle.y,middle.z);
        const auto up=simcore::geo::nativegeo::geoUp(geo.x,geo.y);
        const float cosine=float(std::clamp(glm::dot(sun,up),-1.,1.));
        glm::vec3 sunTransmittance;
        if(lut) sunTransmittance=lut(float(meanHeight),cosine);
        else {
            const double airMass=cosine>.027 ? 1./cosine : 38.;
            for(int channel=0;channel<3;++channel)
                sunTransmittance[channel]=float(std::exp(-airMass*(betaR[channel]*8500.*std::exp(-meanHeight/8500.)+betaM*1200.*std::exp(-meanHeight/1200.))));
        }
        const float phaseCos=float(std::clamp(glm::dot(delta/distance,sun),-1.,1.));
        const float phaseR=3.f/(16.f*kPi)*(1+phaseCos*phaseCos);
        constexpr float g=.76f,g2=g*g;
        const float phaseM=3.f*(1-g2)*(1+phaseCos*phaseCos)/((8*kPi)*(2+g2)*std::pow(1+g2-2*g*phaseCos,1.5f));
        pathRadiance=sunTransmittance*(phaseR+phaseM)*(glm::vec3(1,1,1)-tau)*sunLight;
        return true;
    } catch(const std::invalid_argument&) {return false;}
}

}
