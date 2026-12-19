#pragma once
/// @file ObjLoader.h
/// @brief Wavefront OBJ parsing and a compatibility viewport adapter.
///
/// Geometry and material slots are parsed once in source order. The CPU
/// path is suitable for voxel baking, while the viewport adapter builds
/// VSG nodes and maintains its existing fingerprinted binary cache.

#include <string>
#include <cstdint>
#include <optional>
#include <vector>

#include <vsg/core/ref_ptr.h>
#include <vsg/io/Options.h>
#include <vsg/maths/vec2.h>
#include <vsg/maths/vec3.h>
#include <vsg/maths/vec4.h>

namespace vsg { class Node; class Options; }

namespace vsgraysim {
struct ObjMeshPart;

/// Per-material-slot info (one slot per output StateGroup/VertexIndexDraw,
/// in root-child order).  Consumed by the sensor chain to bind diffuse
/// textures (map_Kd) and Kd colours per material bucket.
struct ObjMaterialSlot
{
    std::string name;
    vsg::vec4   diffuse = vsg::vec4(0.7f, 0.7f, 0.7f, 1.0f);  // Kd
    std::string map_kd;   // map_Kd path token from .mtl (empty = no texture)
};

/// Load a Wavefront .obj file into a vsg::Node.
///
/// @param path     Absolute or resolved path to the .obj file.
/// @param options  VSG options (used for vsg::Builder shader setup
///                 and for resolving any companion files in the
///                 future, e.g. textures).
/// @param out_slots Optional; when non-null it is filled with one
///                 ObjMaterialSlot per root child (material bucket),
///                 in the same order as the returned Group's children.
///                 On the .vsgb cache-hit path the slots come from the
///                 "<obj>.vsgb.slots" sidecar; if that sidecar is
///                 missing the cache is considered stale and the source
///                 is re-parsed (so slots are always consistent with
///                 the returned geometry).
/// @param parsed Optional native geometry already decoded for physics.
/// @return A vsg::Node containing the triangulated geometry, or
///         null on failure (file not readable, no geometry, etc.).
vsg::ref_ptr<vsg::Node>
loadObjNode(const std::string& path,
            vsg::ref_ptr<vsg::Options> options,
            std::vector<ObjMaterialSlot>* out_slots = nullptr,
            const std::vector<ObjMeshPart>* parsed = nullptr);

} // namespace vsgraysim
