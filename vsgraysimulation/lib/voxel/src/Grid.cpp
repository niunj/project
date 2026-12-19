#include <vsgraysim/voxel/Grid.h>
#include <cmath>
#include <glm/geometric.hpp>

namespace vsgraysim::voxel {
Grid::Grid(glm::dvec3 origin,double step,Cell dimensions)
    :origin_(origin),step_(step),dimensions_(dimensions) {
    if(!std::isfinite(step)||step<=0)throw std::invalid_argument("invalid voxel spacing");
    for(int axis=0;axis<3;++axis) {
        const int n=dimensions[axis];
        if(n<=0||size_>maxCells/size_t(n))throw std::invalid_argument("invalid voxel dimensions");
        size_*=n;
        const auto high=origin[axis]+n*step;
        if(!std::isfinite(origin[axis])||!std::isfinite(high)||high<=origin[axis])
            throw std::invalid_argument("invalid voxel chart");
    }
}

std::optional<Cell> Grid::locate(glm::dvec3 local) const noexcept {
    Cell result{};
    for(int axis=0;axis<3;++axis) {
        const auto n=dimensions_[axis];
        if(!(local[axis]>=origin_[axis]&&local[axis]<origin_[axis]+n*step_))return {};
        result[axis]=std::min(n-1,int((local[axis]-origin_[axis])/step_));
    }
    return result;
}

size_t Volume::edit(Operation op,Shape shape,glm::dvec3 centre,glm::dvec3 half) {
    const auto& dims=grid_.dimensions();
    if(shape==Shape::Sphere)half=glm::dvec3(half.x);
    Cell first{},end=dims;
    for(int a=0;a<3;++a) {
        if(!std::isfinite(centre[a])||!std::isfinite(half[a])||half[a]<=0)
            throw std::invalid_argument("invalid voxel brush");
        if(op==Operation::Intersect)continue;
        const double lo=(centre[a]-half[a]-grid_.origin()[a])/grid_.cellSize();
        const double hi=(centre[a]+half[a]-grid_.origin()[a])/grid_.cellSize();
        first[a]=int(std::clamp(std::floor(lo),0.,double(dims[a])));
        end[a]=int(std::clamp(std::floor(hi)+1.,0.,double(dims[a])));
    }
    size_t changed=0;
    for(int z=first[2];z<end[2];++z)for(int y=first[1];y<end[1];++y)for(int x=first[0];x<end[0];++x) {
        const auto i=grid_.index(x,y,z);
        if(cells_[i]==(op==Operation::Union))continue;
        const auto delta=grid_.centre(x,y,z)-centre;
        const bool inside=shape==Shape::Sphere?glm::dot(delta,delta)<=half.x*half.x:
            std::abs(delta.x)<=half.x&&std::abs(delta.y)<=half.y&&std::abs(delta.z)<=half.z;
        if(inside!=(op==Operation::Intersect))changed+=cells_.set(i,op==Operation::Union);
    }
    return changed;
}

// Physical damage retains the historical Euclidean comparison (including
// its rounding on the boundary). Boolean authoring uses squared distance.
size_t Volume::removeSphere(glm::dvec3 centre,double radius) {
    if(!std::isfinite(glm::length(centre))||!std::isfinite(radius)||radius<=0)return 0;
    Cell first{},end{};
    for(int a=0;a<3;++a) {
        const auto n=double(grid_.dimensions()[a]);
        const auto lo=std::floor((centre[a]-radius-grid_.origin()[a])/grid_.cellSize());
        const auto hi=std::floor((centre[a]+radius-grid_.origin()[a])/grid_.cellSize());
        first[a]=int(std::clamp(lo,0.,n));
        end[a]=int(std::clamp(hi+1,0.,n));
    }
    size_t removed=0;
    for(int z=first[2];z<end[2];++z)for(int y=first[1];y<end[1];++y)for(int x=first[0];x<end[0];++x) {
        const auto i=grid_.index(x,y,z);
        if(cells_[i]&&glm::length(grid_.centre(x,y,z)-centre)<=radius)removed+=cells_.set(i,false);
    }
    return removed;
}

size_t Volume::settle() {
    const auto& dims=grid_.dimensions();
    size_t moved=0;
    for(int z=0;z<dims[2];++z)for(int x=0;x<dims[0];++x) {
        int destination=0;
        for(int y=0;y<dims[1];++y) {
            const auto source=grid_.index(x,y,z);
            if(!cells_[source])continue;
            if(destination!=y) {
                cells_.set(source,false);
                cells_.set(grid_.index(x,destination,z),true);
                ++moved;
            }
            ++destination;
        }
    }
    return moved;
}
}
