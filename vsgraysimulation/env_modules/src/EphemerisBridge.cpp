#include <rocky_env/PhysicalSky.h>
#include <vsgraysim/render/detail/CelestialOrbit.h>

#include <algorithm>


#include <cmath>

namespace rockyenv::physical {

namespace {

// Howard Hinnant 公历算法: 公历日期 → 自 1970-01-01 起的天数 (支持任意年/月)。
long long civilToDays(int y, int m, int d)
{
    y -= (m <= 2);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = static_cast<unsigned>(153 * (m + (m > 2 ? -3 : 9)) + 2) / 5
                         + static_cast<unsigned>(d) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<long long>(era) * 146097 + static_cast<long long>(doe) - 719468;
}

// 自 1970-01-01 起的天数 → 公历日期。
void daysToCivil(long long z, int& y, int& m, int& d)
{
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long yy = static_cast<long long>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    m = static_cast<int>(mp + (mp < 10 ? 3 : -9));
    y = static_cast<int>(yy + (m <= 2));
}

}  // namespace

void Ephemeris::setDateTime(int year, int month, int day, double hoursUtc)
{
    // 归一化: hoursUtc 允许越界 (如 25.5 / -2.0), 正确进位到日/月/年。
    // 旧实现不处理月/年边界, 长时仿真倍速推进后日期会非法。
    long long dayShift = static_cast<long long>(std::floor(hoursUtc / 24.0));
    double h = hoursUtc - static_cast<double>(dayShift) * 24.0;

    long long days = civilToDays(year, month, day) + dayShift;
    int ny, nm, nd;
    daysToCivil(days, ny, nm, nd);

    year_ = ny;
    month_ = nm;
    day_ = nd;
    hoursUtc_ = h;
    const auto orbit=vsgraysim::render::detail::celestialOrbit(days,h);
    sidereal_=orbit.greenwichSiderealRadians;
    sun_ecef_={orbit.sunEcef[0],orbit.sunEcef[1],orbit.sunEcef[2]};
    moon_ecef_={orbit.moonEcef[0],orbit.moonEcef[1],orbit.moonEcef[2]};
    valid_ = true;
}

namespace {

// 天体 ECEF 位置 + 锚点 ENU→ECEF 矩阵 → 单位方向 (ECEF/ENU) + 高度角/方位角。
bool bodyToENU(const glm::dvec3& bodyECEF, const glm::dmat4& enuToEcef,
               EnvSunInfo& out,double radius,float* angularRadius)
{
    const glm::dvec3 anchorECEF(enuToEcef[3][0], enuToEcef[3][1], enuToEcef[3][2]);
    glm::dvec3 dirECEF = bodyECEF - anchorECEF;
    const double len = std::sqrt(dirECEF.x * dirECEF.x +
                                 dirECEF.y * dirECEF.y +
                                 dirECEF.z * dirECEF.z);
    if (len < 1e-9) return false;
    if(angularRadius)*angularRadius=float(std::asin(std::clamp(radius/len,0.,1.)));
    dirECEF = glm::dvec3(dirECEF.x / len, dirECEF.y / len, dirECEF.z / len);

    const glm::dmat4 inv = glm::inverse(enuToEcef);
    const glm::dvec4 en4 = inv * glm::dvec4(dirECEF.x, dirECEF.y, dirECEF.z, 0.0);
    glm::dvec3 dirENU(en4.x, en4.y, en4.z);
    const double lenu = std::sqrt(dirENU.x * dirENU.x +
                                  dirENU.y * dirENU.y +
                                  dirENU.z * dirENU.z);
    if (lenu < 1e-9) return false;
    dirENU = glm::dvec3(dirENU.x / lenu, dirENU.y / lenu, dirENU.z / lenu);

    constexpr double RAD2DEG = 180.0 / 3.14159265358979323846;
    const double el = std::asin(std::max(-1.0, std::min(1.0, dirENU.y)));
    const double az = std::atan2(dirENU.x, -dirENU.z);

    out.dirECEF = glm::vec3(static_cast<float>(dirECEF.x),
                            static_cast<float>(dirECEF.y),
                            static_cast<float>(dirECEF.z));
    out.dirENU = glm::vec3(static_cast<float>(dirENU.x),
                           static_cast<float>(dirENU.y),
                           static_cast<float>(dirENU.z));
    out.elevationDeg = static_cast<float>(el * RAD2DEG);
    out.azimuthDeg   = static_cast<float>(az * RAD2DEG);
    return true;
}

}  // namespace

bool Ephemeris::sunInfo(const glm::dmat4& enuToEcef, EnvSunInfo& out,float* angularRadius) const
{
    return valid_ && bodyToENU(sun_ecef_,enuToEcef,out,695700000.,angularRadius);
}

bool Ephemeris::moonInfo(const glm::dmat4& enuToEcef, EnvSunInfo& out,
                               float& phase,float* angularRadius) const
{
    if(!valid_ || !bodyToENU(moon_ecef_,enuToEcef,out,1737400.,angularRadius)) return false;
    phase=float(.5*(1.-std::clamp(glm::dot(glm::normalize(sun_ecef_),glm::normalize(moon_ecef_)),-1.,1.)));
    return true;
}

}  // namespace rockyenv::physical
