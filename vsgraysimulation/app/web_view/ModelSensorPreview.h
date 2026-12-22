#pragma once

#include <QImage>
#include <nlohmann/json.hpp>
#include <glm/glm.hpp>
#include <array>
#include <memory>
#include <string>

namespace vsgraysim::earth {
class VoxelScene;
class VoxelSensorSession;
}

namespace vsgraysim::gui {
class ModelSensorPreview {
public:
    explicit ModelSensorPreview(const nlohmann::json& specification);
    ~ModelSensorPreview();
    QImage render(const nlohmann::json& camera);

private:
    QImage image(const glm::dvec3& direction, const glm::dmat4& inversePose, double zoom,
                 const nlohmann::json& experiment);
    QImage echo(double azimuth, double elevation);
    QImage radar(double azimuth, double elevation);
    double echoStrength(double azimuth,double elevation);
    std::unique_ptr<earth::VoxelScene> scene_;
    std::unique_ptr<earth::VoxelSensorSession> sensors_;
    std::string band_, product_;
    nlohmann::json defaultPose_;
    double windowLow_=0., windowMid_=0., windowHigh_=0.;
    double span_=0., radarDistance_=0., frequencyGhz_=0.;
    glm::dvec3 aim_;
    std::array<glm::dvec3,8> corners_;
    bool temporaryVoxels_=false;
    static constexpr size_t radarAspects=24;
    double sweepElevation_=100.;
    std::array<double,radarAspects> sweep_{};
};
}
