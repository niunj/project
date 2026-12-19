#pragma once

#include <vsgraysim/render/NativeEarth.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>

namespace vsgraysim::capture {

// Capture uses the actual cap edges in an authored raster-only coastal archive
// so the streamed backdrop can join the surveyed local terrain. Leave water
// gaps absent from the profile rather than making an artificial skirt there.
inline std::shared_ptr<const render::NativeEarthSettings::ChartSurface::EdgeProfiles>
coastalEdgeProfiles(const render::NativeVoxelScene& scene, const std::array<double, 4>& bounds) {
    using Profiles = render::NativeEarthSettings::ChartSurface::EdgeProfiles;
    using Sample = render::NativeEarthSettings::ChartSurface::EdgeSample;
    const auto [west, north, east, south] = bounds;
    constexpr double tolerance = .005;
    constexpr double sampleSpacingM = 4.;
    const Sample missing{std::numeric_limits<float>::quiet_NaN(), {0.f, 1.f, 0.f}};
    auto profiles = std::make_shared<Profiles>();
    for (size_t side = 0; side < profiles->size(); ++side) {
        const double length = side < 2 ? south-north : east-west;
        const auto count = size_t(std::clamp(std::ceil(length/sampleSpacingM)+1., 2., 257.));
        (*profiles)[side].assign(count, missing);
    }

    bool sampled = false;
    const std::array border{west, east, north, south};
    const auto add = [&](size_t side, const render::NativeSurfaceVertex& p, const render::NativeSurfaceVertex& q) {
        const size_t axis = side < 2 ? 0 : 2;
        if (std::abs(p.position[axis]-border[side]) > tolerance ||
            std::abs(q.position[axis]-border[side]) > tolerance) return;
        const size_t along = 2-axis;
        const double a = p.position[along], b = q.position[along];
        if (std::abs(a-b) <= tolerance) return;
        const double start = side < 2 ? north : west;
        const double end = side < 2 ? south : east;
        auto& edge = (*profiles)[side];
        const auto segments = double(edge.size()-1);
        const double low = (std::min(a,b)-tolerance-start)/(end-start)*segments;
        const double high = (std::max(a,b)+tolerance-start)/(end-start)*segments;
        const auto first = size_t(std::clamp(std::ceil(low), 0., segments));
        const auto last = size_t(std::clamp(std::floor(high), 0., segments));
        for (size_t i = first; i <= last; ++i) {
            const double position = std::lerp(start, end, double(i)/segments);
            if (position < std::min(a,b)-tolerance || position > std::max(a,b)+tolerance) continue;
            const float t = float(std::clamp((position-a)/(b-a), 0., 1.));
            const float height = std::lerp(p.position[1], q.position[1], t);
            if (std::isfinite(edge[i].height) && edge[i].height >= height) continue;
            edge[i] = {height, {std::lerp(p.normal[0], q.normal[0], t), std::lerp(p.normal[1], q.normal[1], t),
                                std::lerp(p.normal[2], q.normal[2], t)}};
            sampled = true;
        }
    };

    const auto identity = render::NativeSurfaceDraw{}.pose;
    for (const auto& draw : scene.draws) {
        if (!draw.terrain || draw.transparent || draw.pose != identity || draw.geometry >= scene.geometry.size())
            continue;
        const auto& page = *scene.geometry[draw.geometry];
        const auto& sphere = page.sphere;
        for (size_t side = 0; side < border.size(); ++side) {
            const size_t axis = side < 2 ? 0 : 2;
            if (std::abs(sphere[axis]-border[side]) > sphere[3]+tolerance) continue;
            for (size_t i = 0; i+2 < page.indices.size(); i += 3) {
                const auto& p = page.vertices[page.indices[i]];
                const auto& q = page.vertices[page.indices[i+1]];
                const auto& r = page.vertices[page.indices[i+2]];
                add(side, p, q);
                add(side, q, r);
                add(side, r, p);
            }
        }
    }
    return sampled ? profiles : nullptr;
}

}
