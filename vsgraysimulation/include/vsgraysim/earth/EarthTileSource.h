#pragma once

#include <array>
#include <memory>

namespace vsgraysim::earth {

class EarthSurfaceSnapshot;

struct EarthTileAddress {
    int level=0,x=0,y=0;
    std::array<int,3> key() const { return {level,x,y}; }
    static EarthTileAddress at(double latitude,double longitude,int level);
    EarthTileAddress parent() const;
};

enum class EarthTileWindow { Scene, Observer };

// Select tiles within an already-published dataset. The returned snapshot is
// an immutable data pin. The provider has no scene node or device dependency.
class EarthTileSource {
public:
    virtual ~EarthTileSource()=default;
    virtual std::shared_ptr<const EarthSurfaceSnapshot> select(
        const std::shared_ptr<const EarthSurfaceSnapshot>& published,
        EarthTileAddress focus,EarthTileWindow window) const=0;
};

const EarthTileSource& voxelEarthTileSource();

}
