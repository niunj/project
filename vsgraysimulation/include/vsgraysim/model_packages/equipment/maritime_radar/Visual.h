#pragma once

#include <vsgraysim/model_sdk/EquipmentVisual.h>

namespace vsgraysim::model_packages {

class MaritimeRadarVisual final : public model_sdk::EquipmentVisual {
public:
    explicit MaritimeRadarVisual(std::array<int, 3> color) : color_(color) {}

    model_sdk::EquipmentVisualStyle style(const model_sdk::ApertureDisplay& aperture) const override {
        return {color_, aperture.horizontalDegrees, aperture.verticalDegrees, aperture.rangeMetres,
            model_sdk::EquipmentVolume::RadarLobe};
    }

private:
    std::array<int,3> color_;
};

} // namespace vsgraysim::model_packages
