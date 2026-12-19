#include "native_voxel_coast_display.h"

#include <vsgraysim/earth/EarthDataService.h>
#include <vsgraysim/render/NativeVoxelScene.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <utility>

namespace vsgraysim::render {
namespace {

using Json = nlohmann::json;

struct CapPoint {
    NativeSurfaceVertex vertex;
    double aboveCut;
};

NativeSurfaceVertex intersection(const std::vector<CapPoint>& samples, uint32_t a, uint32_t b) {
    if (a > b) std::swap(a, b);
    const auto& left = samples[a];
    const auto& right = samples[b];
    const float t = float(left.aboveCut / (left.aboveCut - right.aboveCut));
    NativeSurfaceVertex result;
    for (size_t axis = 0; axis < 3; ++axis) {
        result.position[axis] = std::lerp(left.vertex.position[axis], right.vertex.position[axis], t);
        result.normal[axis] = std::lerp(left.vertex.normal[axis], right.vertex.normal[axis], t);
    }
    const float length = std::hypot(result.normal[0], result.normal[1], result.normal[2]);
    for (auto& component : result.normal) component /= length;
    for (size_t axis = 0; axis < 2; ++axis)
        result.uv[axis] = std::lerp(left.vertex.uv[axis], right.vertex.uv[axis], t);
    return result;
}

// Grid samples and interpolated cut edges are shared by adjacent triangles
// within each page. The cut position is evaluated in canonical endpoint order
// on both sides of a page boundary as well.
class CapPage {
public:
    CapPage(uint32_t x, uint32_t z, uint32_t endX, uint32_t endZ, uint32_t n)
        : x_(x), z_(z), width_(endX-x+1), size_(n), grid_(size_t(width_)*(endZ-z+1), UINT32_MAX) {}

    void appendTriangle(const std::vector<CapPoint>& samples, const std::array<uint32_t, 3>& triangle) {
        if (std::all_of(triangle.begin(), triangle.end(), [&](auto node) { return samples[node].aboveCut < 0.; })) return;
        std::array<uint32_t, 4> polygon;
        size_t count = 0;
        uint32_t previous = triangle.back();
        for (const auto current : triangle) {
            const auto currentHeight = samples[current].aboveCut;
            const auto previousHeight = samples[previous].aboveCut;
            if ((currentHeight > 0. && previousHeight < 0.) || (currentHeight < 0. && previousHeight > 0.)) {
                const auto key = std::minmax(previous, current);
                const auto [entry, inserted] = edges_.try_emplace(key, uint32_t(page.vertices.size()));
                if (inserted) page.vertices.push_back(intersection(samples, key.first, key.second));
                polygon[count++] = entry->second;
            }
            if (currentHeight >= 0.) {
                auto& index = grid_[size_t(current / size_ - z_) * width_ + current % size_ - x_];
                if (index == UINT32_MAX) {
                    index = uint32_t(page.vertices.size());
                    page.vertices.push_back(samples[current].vertex);
                }
                polygon[count++] = index;
            }
            previous = current;
        }
        for (size_t next = 1; next + 1 < count; ++next)
            page.indices.insert(page.indices.end(), {polygon[0], polygon[next], polygon[next + 1]});
    }

    NativeGeometryPage page;

private:
    uint32_t x_, z_, width_, size_;
    std::vector<uint32_t> grid_;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> edges_;
};

std::vector<CapPoint> capSamples(const earth::EarthSurfaceSnapshot& surface,
    const earth::EarthSurfaceSnapshot* cut, double epsilon) {
    if (cut && (surface.grid_size != cut->grid_size || surface.vertices().size() != cut->vertices().size()))
        throw std::invalid_argument("terrain cap and shoreline grids differ");
    const auto n = surface.grid_size;
    const auto& points = surface.vertices();
    const auto at = [&](uint32_t x, uint32_t z) -> const auto& { return points[size_t(z) * n + x]; };
    const double dx = (surface.max_x - surface.min_x) / (n - 1);
    const double dz = (surface.max_z - surface.min_z) / (n - 1);
    std::vector<CapPoint> samples;
    samples.reserve(points.size());
    for (uint32_t z = 0; z < n; ++z) for (uint32_t x = 0; x < n; ++x) {
        const auto& p = at(x, z);
        const auto xa = x ? x - 1 : x;
        const auto xb = std::min(x + 1, n - 1);
        const auto za = z ? z - 1 : z;
        const auto zb = std::min(z + 1, n - 1);
        const double gx = (at(xb, z).y - at(xa, z).y) / (dx * (xb - xa));
        const double gz = (at(x, zb).y - at(x, za).y) / (dz * (zb - za));
        const double normalize = 1. / std::hypot(gx, 1., gz);
        const double aboveCut = cut ? p.y - cut->vertices()[size_t(z) * n + x].y - epsilon : 1.;
        samples.push_back({{{float(p.x), float(p.y), float(p.z)},
            {float(-gx * normalize), float(normalize), float(-gz * normalize)},
            {float(x) / (n - 1), float(z) / (n - 1)}}, aboveCut});
    }
    return samples;
}

void appendCoastPages(NativeVoxelScene& scene, const NativeSurfaceDraw& material,
    const earth::EarthSurfaceSnapshot& surface, const earth::EarthSurfaceSnapshot* cut, double epsilon) {
    constexpr uint32_t pageSide = 32;
    const auto samples = capSamples(surface, cut, epsilon);
    const auto n = surface.grid_size;
    for (uint32_t z = 0; z + 1 < n; z += pageSide) for (uint32_t x = 0; x + 1 < n; x += pageSide) {
        const uint32_t endX = std::min(x + pageSide, n - 1);
        const uint32_t endZ = std::min(z + pageSide, n - 1);
        CapPage cap(x, z, endX, endZ, n);
        for (uint32_t row = z; row < endZ; ++row) for (uint32_t col = x; col < endX; ++col) {
            const uint32_t index = row * n + col;
            cap.appendTriangle(samples, {index, index + n, index + 1});
            cap.appendTriangle(samples, {index + 1, index + n, index + n + 1});
        }
        auto& page = cap.page;
        if (page.indices.empty()) continue;
        page.sphere = nativePageSphere(page);
        auto draw = material;
        draw.geometry = uint32_t(scene.geometry.size());
        draw.lod = {};
        scene.geometry.push_back(std::make_shared<const NativeGeometryPage>(std::move(page)));
        scene.draws.push_back(std::move(draw));
    }
}

}

void exportCoastDisplay(const std::filesystem::path& base,
    const std::filesystem::path& authored, const std::filesystem::path& output) {
    if (std::filesystem::exists(output)) throw std::invalid_argument("coast display output already exists");
    std::ifstream input(authored);
    const auto document = Json::parse(input);
    if (document.at("format") != "voxel-scene-v1") throw std::invalid_argument("coast display needs an authored scene");
    const auto& coordinates = document.at("geo_anchor");
    auto scene = readNativeVoxelScene(base);
    const simcore::geo::GeoAnchor anchor{coordinates.at("lat").get<double>(), coordinates.at("lon").get<double>(),
        coordinates.value("alt", 0.), coordinates.value("heading_deg", 0.)};
    if (scene.anchor != std::array{anchor.lat_deg, anchor.lon_deg, anchor.alt_m, anchor.heading_deg})
        throw std::invalid_argument("coast display and terrain archive use different charts");
    if (scene.revision == UINT64_MAX || scene.contentRevision == UINT64_MAX)
        throw std::invalid_argument("coast display revision exceeded archive limits");

    std::map<std::string, const Json*> coastal;
    for (const auto& object : document.at("objects")) {
        const auto& source = object.at("source");
        if (object.value("role", "") == std::string("terrain") && source.value("type", "") == std::string("earth") &&
            (!scene.ocean || source.contains("sea_surface_mask")))
            coastal.emplace(object.at("id").get<std::string>(), &source);
    }
    if (coastal.empty()) throw std::invalid_argument("no raster terrain objects for display pages");
    for (const auto& solid : scene.solids) if (coastal.contains(solid.object))
        throw std::invalid_argument("coast display replacement requires a raster surface: " + solid.object);

    const auto oldGeometry = std::exchange(scene.geometry, {});
    const auto oldDraws = std::exchange(scene.draws, {});
    std::map<uint32_t, uint32_t> retained;
    const auto retain = [&](uint32_t& index) {
        if (index == UINT32_MAX) return;
        const auto [entry, inserted] = retained.try_emplace(index, uint32_t(scene.geometry.size()));
        if (inserted) scene.geometry.push_back(oldGeometry.at(index));
        index = entry->second;
    };
    std::map<std::string, NativeSurfaceDraw> materials;
    for (auto draw : oldDraws) {
        if (coastal.contains(draw.object)) {
            if (!draw.terrain || draw.transparent || draw.pose != NativeSurfaceDraw{}.pose)
                throw std::invalid_argument("coast display needs an opaque georeferenced terrain surface: " + draw.object);
            const auto [entry, inserted] = materials.try_emplace(draw.object, draw);
            if (!inserted && entry->second.texture != draw.texture)
                throw std::invalid_argument("coast display needs one orthophoto per terrain object: " + draw.object);
            continue;
        }
        retain(draw.geometry);
        for (auto& lod : draw.lod) retain(lod.geometry);
        scene.draws.push_back(std::move(draw));
    }

    const auto preserved = scene.draws.size();
    for (const auto& [object, material] : materials) {
        const auto& source = *coastal.at(object);
        auto settings = source.at("earth");
        settings["imagery_size"] = 2;
        settings["strict"] = true;
        const auto load = [&](const Json& path) {
            return earth::EarthDataService::loadMap(earth::EarthDataService::resolveUri(path.get<std::string>(),
                authored.string()), anchor, settings);
        };
        const auto surface = load(source.at("map"));
        if (const auto mask = source.find("sea_surface_mask"); mask != source.end()) {
            const auto cut = load(mask->at("map"));
            appendCoastPages(scene, material, *surface, cut.get(), mask->value("epsilon_m", 0.));
        } else {
            appendCoastPages(scene, material, *surface, nullptr, 0.);
        }
    }
    if (scene.draws.size() == preserved) throw std::invalid_argument("no visible terrain surface pages were produced");
    ++scene.revision;
    ++scene.contentRevision;
    writeNativeVoxelScene(output, scene);
    std::cout << "Continuous terrain display: " << materials.size() << " terrain objects, "
        << (scene.draws.size() - preserved) << " cap-only pages, " << preserved << " retained scene draws\n";
}

}
