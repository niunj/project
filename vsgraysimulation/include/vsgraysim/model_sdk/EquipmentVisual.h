#pragma once

#include <array>
#include <string_view>

namespace vsgraysim::model_sdk {

struct ApertureDisplay {
    double horizontalDegrees;
    double verticalDegrees;
    double rangeMetres;
};

enum class EquipmentVolume { RadarLobe, ImagingFrustum };

struct EquipmentVisualStyle {
    std::array<int, 3> rgb;
    double horizontalDegrees;
    double verticalDegrees;
    double rangeMetres;
    EquipmentVolume volume;
};

class IEquipmentVisual {
public:
    virtual ~IEquipmentVisual() = default;
    virtual EquipmentVisualStyle style(const ApertureDisplay&) const = 0;
};

using EquipmentVisual = IEquipmentVisual;

} // namespace vsgraysim::model_sdk
