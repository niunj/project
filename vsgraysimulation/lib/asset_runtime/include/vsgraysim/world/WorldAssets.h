#pragma once
#include <filesystem>
#include <memory>
namespace vsgraysim::world {
// A transient, immutable source identity. No image data or device handles in
// the simulation snapshot. New scene loads get a fresh identity, even at tick 0.
struct WorldAssets {
    std::filesystem::path manifest;
    static std::shared_ptr<const WorldAssets> resolve(const std::filesystem::path& scene,
                                                      const std::filesystem::path& explicitManifest={});
};
}
