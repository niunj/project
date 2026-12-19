#pragma once
#include <vsgraysim/spatial/GeoAnchor.h>
#include <glm/glm.hpp>
#include <algorithm>
#include <limits>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::spatial {
inline double deg2rad(double d) { return d * 3.14159265358979323846 / 180.0; }

/// WGS84 大地坐标 (纬度/经度/高度, 度/米) → 地心地固 ECEF (米)。
inline glm::dvec3 geodeticToECEF(double lat_deg, double lon_deg, double alt_m)
{
    if (!std::isfinite(lat_deg) || std::abs(lat_deg) > 90.0 ||
        !std::isfinite(lon_deg) || !std::isfinite(alt_m))
        throw std::invalid_argument("invalid WGS84 geodetic coordinate");
    const double lat = deg2rad(lat_deg);
    const double lon = deg2rad(std::remainder(lon_deg, 360.0));
    const double sinLat = std::sin(lat), cosLat = std::cos(lat);
    const double sinLon = std::sin(lon), cosLon = std::cos(lon);
    const double N = GeoAnchor::kEarthA /
                     std::sqrt(1.0 - GeoAnchor::kEarthE2 * sinLat * sinLat);
    return glm::dvec3(
        (N + alt_m) * cosLat * cosLon,
        (N + alt_m) * cosLat * sinLon,
        (N * (1.0 - GeoAnchor::kEarthE2) + alt_m) * sinLat);
}

/// 锚点处的东向单位矢量 (ECEF)。
inline glm::dvec3 geoEast(double /*lat_deg*/, double lon_deg)
{
    const double lon = deg2rad(lon_deg);
    return glm::dvec3(-std::sin(lon), std::cos(lon), 0.0);
}

/// 锚点处的当地铅垂(上)单位矢量 (ECEF)。
inline glm::dvec3 geoUp(double lat_deg, double lon_deg)
{
    const double lat = deg2rad(lat_deg);
    const double lon = deg2rad(lon_deg);
    return glm::dvec3(std::cos(lat) * std::cos(lon),
                      std::cos(lat) * std::sin(lon),
                      std::sin(lat));
}
/// 构造 局部 ENU 作业系 → ECEF/世界 的刚体变换矩阵。
/// 列向量: c0=East(局部X), c1=Up(局部Y), c2=East×Up(局部Z), c3=锚点ECEF。
inline glm::dmat4 makeEnuToWorldMatrix(const GeoAnchor& a)
{
    const glm::dvec3 E = geoEast(a.lat_deg, a.lon_deg);
    const glm::dvec3 U = geoUp(a.lat_deg, a.lon_deg);
    const glm::dvec3 Z = glm::cross(E, U);   // = -North, 保证右手系
    const glm::dvec3 P = geodeticToECEF(a.lat_deg, a.lon_deg, a.alt_m);
    const double h = deg2rad(a.heading_deg);
    if (!std::isfinite(h)) throw std::invalid_argument("invalid grid heading");
    const auto Xh = E * std::cos(h) + Z * std::sin(h);
    const auto Zh = Z * std::cos(h) - E * std::sin(h);
    return glm::dmat4(glm::dvec4(Xh, 0.0),
                      glm::dvec4(U, 0.0),
                      glm::dvec4(Zh, 0.0),
                      glm::dvec4(P, 1.0));
}

// Construct once per immutable grid. Matrix columns are East, Up, South
// rotated by grid heading. No heap allocation or global coordinate cache.
class LocalFrame {
    glm::dmat4 matrix_;
public:
    explicit LocalFrame(const GeoAnchor& anchor):matrix_(makeEnuToWorldMatrix(anchor)) {}
    const glm::dmat4& matrix() const noexcept {return matrix_;}
    glm::dvec3 toECEF(const glm::dvec3& local) const noexcept {
        return glm::dvec3(matrix_*glm::dvec4(local,1.0));
    }
    glm::dvec3 toLocal(const glm::dvec3& world) const noexcept {
        const auto delta=world-glm::dvec3(matrix_[3]);
        return {glm::dot(delta,glm::dvec3(matrix_[0])),glm::dot(delta,glm::dvec3(matrix_[1])),
                glm::dot(delta,glm::dvec3(matrix_[2]))};
    }
};
inline glm::dvec3 localToECEF(const GeoAnchor& anchor,const glm::dvec3& local) {
    return LocalFrame(anchor).toECEF(local);
}
inline glm::dvec3 ecefToLocal(const GeoAnchor& anchor,const glm::dvec3& world) {
    return LocalFrame(anchor).toLocal(world);
}

/// ECEF (米) → WGS84 大地坐标, 返回 (纬度度, 经度度, 椭球高米)。
inline glm::dvec3 ecefToGeodetic(double x, double y, double z)
{
    const double a   = GeoAnchor::kEarthA;
    const double e2  = GeoAnchor::kEarthE2;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
        std::hypot(std::hypot(x, y), z) < 1.0)
        throw std::invalid_argument("undefined or nonfinite ECEF coordinate");
    const double lon = std::atan2(y, x);
    const double p = std::hypot(x, y);
    double lat = std::atan2(z, p * (1.0 - e2));
    for (int i = 0; i < 12; ++i) {
        const double sl = std::sin(lat);
        const double N = a / std::sqrt(1.0 - e2 * sl * sl);
        const double next = std::atan2(z + e2 * N * sl, p);
        if (std::abs(next - lat) < 1e-15) { lat = next; break; }
        lat = next;
    }
    // Projection onto the ellipsoid normal stays well conditioned at poles.
    const double sl = std::sin(lat);
    const double alt = p * std::cos(lat) + z * sl - a * std::sqrt(1.0 - e2 * sl * sl);
    return glm::dvec3(lat * 180.0 / 3.14159265358979323846,
                      lon * 180.0 / 3.14159265358979323846,
                      alt);
}

/// 世界(ECEF)射线与 WGS84 椭球求交 (最近命中)。
/// @param origin 射线原点 (ECEF, 米)
/// @param dir    射线方向 (单位化)
/// @param hit    输出命中点 (ECEF, 米)
/// @return 是否命中 (射线在椭球外且指向前方)。
inline bool rayIntersectEllipsoid(const glm::dvec3& origin, const glm::dvec3& dir,
                                  glm::dvec3& hit)
{
    const double a = GeoAnchor::kEarthA;
    const double f = 1.0 / 298.257223563;
    const double b = a * (1.0 - f);
    const glm::dvec3 r(a, a, b);
    // 缩放到单位球: P' = P ./ r
    const glm::dvec3 O(origin.x / r.x, origin.y / r.y, origin.z / r.z);
    const glm::dvec3 D(dir.x / r.x,    dir.y / r.y,    dir.z / r.z);
    const double A = glm::dot(D, D);
    const double B = 2.0 * glm::dot(O, D);
    const double C = glm::dot(O, O) - 1.0;
    if (!(A > 0.0) || !std::isfinite(A) || !std::isfinite(B) || !std::isfinite(C)) return false;
    double disc = B * B - 4.0 * A * C;
    const double tolerance = 16 * std::numeric_limits<double>::epsilon() *
                             (B * B + std::abs(4.0 * A * C));
    if (disc < -tolerance) return false;
    disc = std::max(disc, 0.0);
    const double q = -0.5 * (B + std::copysign(std::sqrt(disc), B));
    double t0 = q / A;
    double t1 = q != 0.0 ? C / q : t0;
    if (t0 > t1) std::swap(t0, t1);
    const double t = t0 >= 0.0 ? t0 : t1;
    if (t < 0.0) return false;
    hit = origin + dir * t;
    return true;
}

} // namespace vsgraysim::spatial
