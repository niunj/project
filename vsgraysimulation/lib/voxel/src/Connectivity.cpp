#include <vsgraysim/voxel/Grid.h>
namespace vsgraysim::voxel {
Components partition(const Grid& grid,const Occupancy& cells,const std::set<uint64_t>& brokenFaces,
                     size_t maxPieces) {
    if(cells.size()!=grid.size())throw std::invalid_argument("invalid connectivity field");
    Components result;
    if(!cells.count())return result;
    const auto dims=grid.dimensions();
    const uint32_t strides[3]={1u,uint32_t(dims[0]),uint32_t(dims[0]*dims[1])};
    const bool labelled=!brokenFaces.empty();
    std::vector<bool> visited;
    if(labelled)result.labels.assign(cells.size(),-1);
    else visited.resize(cells.size());
    auto seen=[&](uint32_t i){return labelled?result.labels[i]>=0:bool(visited[i]);};
    cells.visitOccupied([&](size_t index) {
        const auto start=uint32_t(index);
        if(seen(start))return;
        if(result.pieces.size()>=maxPieces)throw std::length_error("voxel component budget exceeded");
        const auto label=int(result.pieces.size());
        auto& queue=result.pieces.emplace_back();
        auto push=[&](uint32_t i){
            if(labelled)result.labels[i]=label;
            else visited[i]=true;
            queue.push_back(i);
        };
        push(start);
        for(size_t head=0;head<queue.size();++head) {
            const auto current=queue[head];
            const Cell position=grid.coordinates(current);
            for(int axis=0;axis<3;++axis)for(int sign:{-1,1}) {
                if(unsigned(position[axis]+sign)>=unsigned(dims[axis]))continue;
                const auto next=sign<0?current-strides[axis]:current+strides[axis];
                if(!cells[next]||seen(next))continue;
                if(labelled&&brokenFaces.count(uint64_t(std::min(current,next))*3+axis))continue;
                push(next);
            }
        }
    });
    return result;
}

std::vector<Cluster> Volume::clusters(size_t minimumVoxels) const {
    const auto stepM=grid_.cellSize();
    std::vector<Cluster> clusters;
    if(!cells_.count()||minimumVoxels>cells_.count())return clusters;
    auto components=partition(grid_,cells_);
    for(const auto& piece:components.pieces) {
        if(piece.size()<minimumVoxels)continue;
        Cluster cluster;
        cluster.voxels.reserve(piece.size());
        for(const auto i:piece)cluster.voxels.push_back(grid_.coordinates(i));
        cluster.count = cluster.voxels.size();
        glm::dvec3 sum{}, min{1e30, 1e30, 1e30}, max{-1e30, -1e30, -1e30};
        for (const auto& v : cluster.voxels) {
            const auto c = grid_.centre(v[0], v[1], v[2]);
            sum += c;
            for (int a = 0; a < 3; ++a) { min[a] = std::min(min[a], c[a]); max[a] = std::max(max[a], c[a]); }
        }
        cluster.centre = sum / double(cluster.count);
        cluster.halfExtents = (max - min) * .5 + glm::dvec3(stepM, stepM, stepM) * .5;
        clusters.push_back(std::move(cluster));
    }
    std::sort(clusters.begin(), clusters.end(),
              [](const Cluster& a, const Cluster& b) { return a.count > b.count; });
    return clusters;
}

}
