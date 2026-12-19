#pragma once

namespace vsgraysim::render {

// Matches the voxel PBR diagnostic branches. Vector views encode [-1,1]
// into [0,1] in camera space. All outputs are linear before presentation.
enum class MaterialView {
    Shaded, BaseColor, Normal, Tangent, Roughness, Metalness, Emission,
    GeometricNormal, Occlusion, SunDiffuse,
    SunDirect, SunVisibility, SkyDiffuse, LocalDiffuse, EnvironmentSpecular,
    OtherLights, LightingTotal, OpenSkyDiffuse,
    GlassReflection, GlassTransmission, GlassAbsorption, GlassBackground
};

}
