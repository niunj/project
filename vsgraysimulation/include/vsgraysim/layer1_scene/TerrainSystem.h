#pragma once
/// @file TerrainSystem.h
/// @brief Editable procedural terrain for simulation and rendering (Layer 1).
///
/// Data model
/// ----------
/// A CPU height-field grid (N x N samples, world extent `extent` meters)
/// is the single source of truth.  The two surface streams are versioned independently.
///
/// Features
/// --------
///   - Procedural terrain generation: flat / plains / hills / mountains /
///     desert / canyon / island (seeded value-noise fBm & ridged noise),
///     plus composite biome presets gobi / swamp / ocean that bundle their
///     characteristic water body.
///   - Procedural water: ocean / lake / river / pond.  The water surface
///     mesh is derived from the height-field contour at the water level,
///     so it always follows the carved banks / river bed exactly.
///   - Brush editing: raise / lower / smooth / flatten / noise / plateau /
///     erode with a radial fall-off, plus ray-cast picking (`pick()`).
///   - Height-map save / load (custom binary .ter format) and raw
///     height-field snapshot access for host-side undo/redo.
///
/// Visualisation
/// -------------
/// The terrain is textured with a procedural 256x256 colour map that is
/// re-derived from the height-field after every generation/water/brush
/// change: sand near the water line, grass on flat ground, rock on steep
/// slopes and snow on high peaks.  Water uses a translucent procedural
/// texture.
#ifndef VSGRAYSIM_LAYER1_SCENE_TERRAIN_SYSTEM_H
#define VSGRAYSIM_LAYER1_SCENE_TERRAIN_SYSTEM_H

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace vsgraysim {

enum class TerrainType { Flat = 0, Plains, Hills, Mountains, Desert, Canyon, Island,
                         Gobi, Swamp, Ocean };
enum class WaterType  { None = 0, Ocean, Lake, River, Pond };
enum class BrushMode  { None = 0, Raise, Lower, Smooth, Flatten, Noise, Plateau, Erode };

class TerrainSystem {
public:
    explicit TerrainSystem(uint32_t grid = 256, double extent = 1000.0,
                           double height_scale = 60.0);

    // ------------------------------------------------------------------
    // Parameters (grid changes rebuild the mesh -> recompile needed)
    // ------------------------------------------------------------------
    void      setGrid(uint32_t n);            ///< samples per side
    uint32_t  grid() const { return n_; }
    void      setExtent(double e);            ///< world size (m)
    double    extent() const { return extent_; }
    void      setHeightScale(double s);       ///< max terrain height (m)
    double    heightScale() const { return height_scale_; }
    void      setSeed(uint32_t s) { seed_ = s; }
    uint32_t  seed() const { return seed_; }
    double    cellSize() const { return cell_size_; }

    // ------------------------------------------------------------------
    // Procedural generation
    // ------------------------------------------------------------------
    void       generate(TerrainType type);    ///< regenerate heights (keeps water type)
    TerrainType terrainType() const { return terrain_type_; }

    // ------------------------------------------------------------------
    // Water
    // ------------------------------------------------------------------
    void       applyWater(WaterType type);    ///< carve features + rebuild water mesh
    void       setWaterLevel(double level);   ///< water surface altitude (m)
    WaterType  waterType() const { return water_type_; }
    double     waterLevel() const { return water_level_; }

    // ------------------------------------------------------------------
    // Brush editing
    // ------------------------------------------------------------------
    /// Apply a brush stroke centred at world (x, z).
    /// `target_height` is used by Flatten (absolute metres).
    void applyBrush(double world_x, double world_z, BrushMode mode,
                    double radius, double strength, double target_height = 0.0);

    /// The Plateau brush latches its target height on the first sample
    /// after this call (typically at stroke start).
    void resetPlateauCapture() { plateau_captured_ = false; }

    // ------------------------------------------------------------------
    // Height-field snapshots (host-side undo/redo)
    // ------------------------------------------------------------------
    const std::vector<double>& heightsData() const { return heights_; }
    /// Replace heights (must match current grid size); refreshes mesh.
    bool setHeightsData(const std::vector<double>& h);

    /// Ray cast (world space) against the height-field.  Returns the
    /// world hit coordinates.  Step-based DDA with bisection refinement.
    bool pick(const glm::dvec3& origin, const glm::dvec3& dir,
              double& world_x, double& world_z,
              double max_dist = 2.0e4) const;

    // ------------------------------------------------------------------
    // Queries
    // ------------------------------------------------------------------
    double heightAtWorld(double wx, double wz) const;  ///< bilinear sample
    void   heightRange(double& lo, double& hi) const;
    glm::vec3 normalAtWorld(double wx, double wz) const;

    // ------------------------------------------------------------------
    // Scene integration
    // ------------------------------------------------------------------
    // The authoring thread publishes active ranges after flushPending().
    // Consumers must copy them before yielding to another edit.
    struct Surface {
        std::vector<glm::vec3> positions, normals;
        std::vector<glm::vec2> uv;
        std::vector<uint32_t> indices;
        std::vector<glm::u8vec4> rgba;
        uint32_t indexCount=0, vertexCount=0;
        uint64_t geometryRevision=0, textureRevision=0;
    };
    static constexpr uint32_t textureSize=256;
    const Surface& terrainSurface() const { return terrain_; }
    const Surface& waterSurface() const { return water_; }
    /// A generation change invalidates both streams, including texture storage.
    uint64_t nodeGeneration() const { return node_gen_; }

    /// Rebuild height->normals->water from the internal heights, and mark
    /// the procedural colour texture dirty.  Cheap; call after brushing.
    void touch() { recomputeNormals(); updateVertices(); refreshWaterMesh(); tex_dirty_ = true; }

    /// Called once per frame by the host: regenerates the colour texture if a
    /// brush stroke dirtied it.  (Cost: 256x256 texel regen, <1ms.)
    void flushPending();

    // ------------------------------------------------------------------
    // Persistence
    // ------------------------------------------------------------------
    bool saveHeightmap(const std::string& path) const;
    bool loadHeightmap(const std::string& path);

private:
    void   allocateSurfaces();                    ///< resize surface arrays
    void   updateVertices();                ///< heights_ -> vertex buffer + normals
    void   recomputeNormals();
    void   refreshWaterMesh();              ///< water contour at water_level_
    void   carveFeatures(WaterType type);   ///< lake/river/pond depression carving
    void   computeWaterLevel_();            ///< default water level = 12% above min
    void   regenerateColorTexture();
    double sampleBilinear(double wx, double wz) const;

    uint32_t       n_ = 256;
    double         extent_ = 1000.0;
    double         height_scale_ = 60.0;
    double         cell_size_ = 0.0;
    uint32_t       seed_ = 20260810;
    TerrainType    terrain_type_ = TerrainType::Plains;
    WaterType      water_type_ = WaterType::None;
    double         water_level_ = 6.0;

    std::vector<double>      heights_;      ///< row-major, index = z*n + x, metres
    Surface terrain_, water_;
    uint64_t   node_gen_ = 0;
    bool       tex_dirty_ = false;

    // Plateau brush latch
    bool       plateau_captured_ = false;
    double     plateau_capture_h_ = 0.0;
};

} // namespace vsgraysim

#endif // VSGRAYSIM_LAYER1_SCENE_TERRAIN_SYSTEM_H
