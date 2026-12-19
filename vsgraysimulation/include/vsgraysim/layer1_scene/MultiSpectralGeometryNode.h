#pragma once
#include <utility>
#include <cstdint>
#include <string>
#include <vector>
#include "vsgraysim/core/BandTypes.h"

namespace vsgraysim {

/// One face-range -> geo_unit_id mapping entry held by the node.
struct FaceRangeBinding {
    uint32_t    face_start;
    uint32_t    face_end;
    uint32_t    geo_unit_id_base; ///< `geo_unit_id` of `face_start`
    uint32_t    object_id;
};

class MultiSpectralGeometryNode {
public:
    MultiSpectralGeometryNode() = default;
    explicit MultiSpectralGeometryNode(std::string object_id);

    /// Bind a face range to a contiguous range of geometry-unit IDs.
    void bindFaceRange(uint32_t face_start, uint32_t face_end,
                       uint32_t geo_unit_id_base, uint32_t object_id);

    /// Lookup the `geo_unit_id` for a given face id.
    /// Returns `UINT32_MAX` if the face is not bound.
    uint32_t lookupGeoUnit(uint32_t face_id) const;

    const std::string& objectId() const { return object_id_; }
    void setObjectId(std::string id) { object_id_ = std::move(id); }
    const std::vector<FaceRangeBinding>& bindings() const { return bindings_; }

    /// Mask of wavebands currently bound on this node.
    void setBandMask(uint32_t m) { band_mask_ = m; }
    uint32_t bandMask() const { return band_mask_; }

private:
    std::string                    object_id_;
    std::vector<FaceRangeBinding>  bindings_;
    uint32_t                       band_mask_ = BAND_VIS | BAND_IR | BAND_RADAR | BAND_SAR;
};

} // namespace vsgraysim
