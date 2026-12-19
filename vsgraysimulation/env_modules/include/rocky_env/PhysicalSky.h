#pragma once
#include <glm/glm.hpp>
#include <functional>
namespace rockyenv::physical {
struct EnvSunInfo {
    glm::vec3 dirECEF{0.0f, 1.0f, 0.0f};   ///< 指向太阳的单位方向 (ECEF/世界)
    glm::vec3 dirENU{0.0f, 1.0f, 0.0f};    ///< 指向太阳的单位方向 (锚点 ENU; x=东 y=上 z=南)
    float elevationDeg = 0.0f;             ///< 太阳高度角 (度, 水平=0 天顶=90, 夜为负)
    float azimuthDeg   = 0.0f;             ///< 太阳方位角 (度, 北=0 顺时针)
};
struct AtmosphereState {
    // 太阳
    glm::vec3 sun_dir_enu{0.0f, 1.0f, 0.0f};  ///< 指向太阳 (ENU, 归一化)
    float     sun_el_deg = 0.0f;              ///< 太阳视高度角 (度, 含蒙气差)
    glm::vec3 sun_light{1.0f, 0.98f, 0.92f};  ///< 直射太阳灯光颜色 (随大气质量消光变红变暗; 夜≈0)
    float     sun_az_deg = 0.0f;

    // 天光/环境
    glm::vec3 ambient_light{0.3f, 0.35f, 0.4f};  ///< 环境光 (天光积分近似; 夜≈0)
    float     moon_el_deg = -90.0f;              ///< 月亮高度角 (度)
    glm::vec3 moon_dir_enu{0.0f, 1.0f, 0.0f};    ///< 指向月亮 (ENU, 归一化)
    float     moon_phase = 0.0f;                     ///< 月面照明比例 0..1 (0=朔 1=望)
    glm::vec3 moon_light{0.0f, 0.0f, 0.0f};      ///< 月光平行光颜色 (夜/月出时非0)
    float     exposure = 1.0f;

    // 天空辐射色 (云/海距离雾与反射消费, 取代硬编码 0.72,0.78,0.84)
    glm::vec3 zenith_color{0.20f, 0.42f, 0.72f};
    float     turbidity = 1.0f;
    glm::vec3 horizon_color{0.72f, 0.78f, 0.84f};
    float     is_day = 1.0f;                     ///< 昼=1 夜=0 (太阳高度平滑过渡)

    // P1-2: 能见度/雾联动
    float     extinction_coeff = 0.0f;           ///< 消光系数 (每公里), 由能见度计算
    float     visibility = 10000.0f;             ///< 能见度 (米), 透传供着色器使用
    float     _pad5 = 0.0f;
    float     _pad6 = 0.0f;
};
struct SkyBody {
    glm::vec3 dirECEF{0.0f, 1.0f, 0.0f};  ///< 指向天体 (ECEF/世界)
    glm::vec3 dirENU{0.0f, 1.0f, 0.0f};   ///< 指向天体 (锚点 ENU; x=东 y=上 z=南)
    float     elDeg = 0.0f;               ///< 视高度角 (度, 含蒙气差)
    float     azDeg = 0.0f;               ///< 方位角 (度, 北=0 顺时针)
    float     angularRadius = 0.0f;       ///< Observer-centred angular radius in radians
};
struct SkyBodies {
    SkyBody sun;
    SkyBody moon;
    float   moonPhase = 0.0f;  ///< 月面照明比例 0..1
    double greenwichSiderealRadians = 0.;
    bool    valid = false;
};
struct WeatherParams {
    float visibility = 10000.0f;  ///< 能见度 (米)
    float cloud_cover = 0.5f;     ///< 云量 0..1
    float wind_speed = 6.0f;      ///< 风速 (m/s)
    float precipitation = 0.0f;   ///< 降水强度 0..1
};
class Ephemeris {
public:
    Ephemeris() = default;

    /// 设置 UTC 日期时间 (与场景天空和环境查询使用同一仿真时刻)。
    /// hoursUtc 允许越界 (负/超 24), 内部归一化到合法公历日期。
    void setDateTime(int year, int month, int day, double hoursUtc);

    /// 归一化后的当前日期时间, 供环境消费者查询。
    int    year()  const { return year_; }
    int    month() const { return month_; }
    int    day()   const { return day_; }
    double hoursUtc() const { return hoursUtc_; }
    double greenwichSiderealRadians() const { return sidereal_; }

    /// 计算太阳方向。
    /// @param enuToEcef  EnvFrame::model (锚点 ENU→ECEF; 列为 East/Up/-North/锚点)。
    /// @param out        输出 ECEF/ENU 方向、高度角、方位角。
    /// @return true 成功。
    bool sunInfo(const glm::dmat4& enuToEcef, EnvSunInfo& out,float* angularRadius=nullptr) const;

    /// 计算月亮方向与月相 (0=朔, 1=望)。参数语义同 sunInfo。
    bool moonInfo(const glm::dmat4& enuToEcef, EnvSunInfo& out, float& phase,float* angularRadius=nullptr) const;

    bool valid() const { return valid_; }

private:
    glm::dvec3 sun_ecef_{},moon_ecef_{};
    bool   valid_ = false;
    int    year_  = 2026;
    int    month_ = 9;
    int    day_   = 10;
    double hoursUtc_ = 4.0;
    double sidereal_ = 0.0;
};

AtmosphereState computeAtmosphere(const SkyBodies&,float turbidity,float exposure,const WeatherParams&);

// ECEF metres. The optional sky LUT receives height (m) and the solar zenith cosine.
using SunTransmission=std::function<glm::vec3(float,float)>;
bool sampleAtmospherePath(const glm::vec3& sunLight,const glm::dvec3& sunECEF,
                          const glm::dvec3& fromECEF,const glm::dvec3& toECEF,
                          glm::vec3& tau,glm::vec3& pathRadiance,const SunTransmission& lut={});
}
