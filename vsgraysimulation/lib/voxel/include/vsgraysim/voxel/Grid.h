#pragma once
#include <vsgraysim/voxel/Pages.h>
#include <glm/vec3.hpp>
#include <optional>
#include <set>

namespace vsgraysim::voxel {
using Cell=std::array<int,3>;
class Grid {
public:
    Grid(glm::dvec3 origin,double cell,Cell dimensions);
    const glm::dvec3& origin() const noexcept {return origin_;}
    const Cell& dimensions() const noexcept {return dimensions_;}
    double cellSize() const noexcept {return step_;}
    size_t size() const noexcept {return size_;}
    bool contains(int x,int y,int z) const noexcept {
        return unsigned(x)<unsigned(dimensions_[0])&&unsigned(y)<unsigned(dimensions_[1])&&unsigned(z)<unsigned(dimensions_[2]);
    }
    size_t index(int x,int y,int z) const noexcept {
        return (size_t(z)*dimensions_[1]+y)*dimensions_[0]+x;
    }
    // Index and coordinates are the checked chart's inner-loop operations.
    Cell coordinates(size_t i) const noexcept {
        const auto row=i/dimensions_[0];
        return {int(i%dimensions_[0]),int(row%dimensions_[1]),int(row/dimensions_[1])};
    }
    int neighbour(size_t i,int axis,int sign) const noexcept {
        if(i>=size_||unsigned(axis)>=3||(sign!=-1&&sign!=1))return -1;
        auto cell=coordinates(i);
        cell[axis]+=sign;
        return unsigned(cell[axis])<unsigned(dimensions_[axis])?int(index(cell[0],cell[1],cell[2])):-1;
    }
    glm::dvec3 centre(size_t i) const noexcept {
        const auto cell=coordinates(i);
        return centre(cell[0],cell[1],cell[2]);
    }
    glm::dvec3 centre(int x,int y,int z) const noexcept {
        return origin_+glm::dvec3(x+.5,y+.5,z+.5)*step_;
    }
    std::optional<Cell> locate(glm::dvec3 local) const noexcept;
private:
    glm::dvec3 origin_;
    double step_;
    Cell dimensions_;
    size_t size_=1;
};

// Run order is z then x. Each changed column is reported once, irrespective
// of how many vertical cells have changed. The end coordinate is exclusive.
template<class F>
void visitChangedColumns(const Grid& grid,const Occupancy& before,const Occupancy& after,F&& visit) {
    if(before.size()!=grid.size()||after.size()!=grid.size())
        throw std::invalid_argument("column comparison outside voxel grid");
    const auto [nx,ny,nz]=grid.dimensions();
    const size_t pitch=nx,slab=pitch*ny;
    Occupancy changed(pitch*nz);
    after.visitChanges(before,[&](size_t i){changed.set(i/slab*pitch+i%pitch,true);});
    changed.visitRuns([&](size_t i,size_t n,bool) {
        while(n) {
            const auto x=i%pitch,width=std::min(n,pitch-x);
            visit(int(i/pitch),int(x),int(x+width));
            i+=width;
            n-=width;
        }
    });
}

struct Hit {
    Cell cell{};
    double distance=0;
    glm::dvec3 point{},normal{};
};
struct Cluster {
    std::vector<Cell> voxels;
    glm::dvec3 centre{},halfExtents{};
    size_t count=0;
};
// The face key is 3 * lowerCell + axis. Component and cell order match the
// legacy six-neighbour flood fill, including tie behaviour for equal masses.
// Optional labels are only needed to remap surviving broken face bonds.
struct Components {
    std::vector<std::vector<uint32_t>> pieces;
    std::vector<int> labels;
};
Components partition(const Grid&,const Occupancy&,const std::set<uint64_t>& brokenFaces={},
                     size_t maxPieces=maxCells);

enum class Operation {Union, Subtract, Intersect};
enum class Shape {Box, Sphere};

// A value copy pins the current pages. Mutations detach only on actual writes.
class Volume {
public:
    explicit Volume(Grid grid):grid_(grid),cells_(grid.size()){}
    Volume(Grid grid,Occupancy cells):grid_(grid),cells_(std::move(cells)) {
        if(cells_.size()!=grid.size())throw std::invalid_argument("voxel grid and payload disagree");
    }
    const Grid& grid() const noexcept {return grid_;}
    const Occupancy& cells() const noexcept {return cells_;}
    bool occupied(int x,int y,int z) const noexcept {
        return grid_.contains(x,y,z)&&cells_[grid_.index(x,y,z)];
    }
    std::optional<Hit> raycast(glm::dvec3 origin,glm::dvec3 direction,double range) const;
    std::optional<Hit> sweep(glm::dvec3 origin,glm::dvec3 direction,double radius,double range) const;
    size_t edit(Operation op,Shape shape,glm::dvec3 centre,glm::dvec3 halfExtent);
    size_t removeSphere(glm::dvec3 centre,double radius);
    size_t settle();
    std::vector<Cluster> clusters(size_t minimum=1) const;
private:
    Grid grid_;
    Occupancy cells_;
};
}
