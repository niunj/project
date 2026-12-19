#include <vsgraysim/products/Products.h>
#include <vsgraysim/project/ProjectSerializer.h>
#include <vsgraysim/terrain/BrushEngine.h>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void sameMatrix(const glm::dmat4& a, const glm::dmat4& b) {
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            require(std::abs(a[col][row] - b[col][row]) < 1e-10, "scene transform changed");
}
}

int main(int argc, char** argv) try {
    using namespace vsgraysim;
    require(argc == 2, "expected scratch directory");
    const std::filesystem::path dir(argv[1]);
    std::filesystem::create_directories(dir);
    ProjectSerializer serializer;
    auto scene = SceneProduct::create("native project test");
    Entity entity;
    entity.entity_id = "test-transform";
    auto& transform = entity.world_transform;
    sameMatrix(transform.matrix(), glm::dmat4(1.0));
    // On disk, quaternions are XYZW. GLM's constructor takes WXYZ.
    const double s = std::sqrt(0.5);
    const nlohmann::json legacy = {{"translation", {10.,20.,30.}},
                                   {"rotation", {0.,s,0.,s}}, {"scale", {2.,3.,4.}}};
    legacy.get_to(transform);
    const auto m = transform.matrix();
    require(glm::length(m * glm::dvec4(1,0,0,1) - glm::dvec4(10,20,28,1)) < 1e-10,
            "XYZW rotation or scale order changed");
    sameMatrix(Transform::fromMatrix(m).matrix(), m);
    require(nlohmann::json(transform) == legacy, "legacy transform JSON changed");
    scene->entities.push_back(entity);
    const auto scenePath = (dir / "roundtrip.vsgscene").string();
    require(serializer.saveScene(scene, scenePath), "scene save failed");
    const auto reopened = serializer.loadScene(scenePath);
    require(reopened && reopened->entities.size() == 1, "scene reopen failed");
    sameMatrix(reopened->entities.front().world_transform.matrix(), m);
    KinematicState state;
    nlohmann::json{{"orientation", legacy.at("rotation")}, {"position", legacy.at("translation")}}.get_to(state);
    require(nlohmann::json(state).at("orientation") == legacy.at("rotation"), "orientation order changed");
    sameMatrix(state.body_from_world() * state.world_from_body(), glm::dmat4(1.0));
    require(!TerrainBounds{}.valid(), "empty extent became a world origin tile");
    auto terrain = TerrainProduct::create({}, {{-500,-20,-500}, {500,200,500}}, 5.0, 64);
    const auto terrainPath = (dir / "roundtrip.vsgterrain").string();
    require(serializer.saveTerrain(terrain, terrainPath), "terrain save failed");
    const auto loaded = serializer.loadTerrain(terrainPath);
    require(loaded && loaded->world_bounds.valid() && loaded->world_bounds.min == terrain->world_bounds.min &&
            loaded->world_bounds.max == terrain->world_bounds.max && loaded->keyAt(0,0).tx == 1,
            "terrain extent or addressing changed");
    std::filesystem::remove(scenePath);
    std::filesystem::remove(terrainPath);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
