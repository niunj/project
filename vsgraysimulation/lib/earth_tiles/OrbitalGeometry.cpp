#include <vsgraysim/earth/OrbitalGeometry.h>
#include <vsgraysim/spatial/Geodesy.h>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace vsgraysim::earth {
namespace nativegeo = vsgraysim::spatial;
glm::vec4 OrbitalGeometry::footprint(const TileKey& tile) {
    if (tile[0]<0 || tile[0]>22) throw std::invalid_argument("invalid globe tile level");
    const int rows=1<<tile[0];
    if (tile[1]<0 || tile[1]>=2*rows || tile[2]<0 || tile[2]>=rows)
        throw std::invalid_argument("invalid globe tile address");
    return {float(tile[1]-1)/(2*rows),3.f/(2*rows),
            float(std::max(0,tile[2]-1))/rows,float(std::min(rows,tile[2]+2))/rows};
}

std::optional<double> OrbitalSurface::top(double lat,double lon) const {
    if(!side || side>256 || heights.size()!=2ULL*side*side) return {};
    if(!std::isfinite(lat) || std::abs(lat)>90 || !std::isfinite(lon)) return {};
    double u=std::fmod(lon+180.,360.);
    if(u<0) u+=360.;
    const auto i=std::min(unsigned(u*side/180.),2*side-1);
    const auto j=std::min(unsigned((90.-lat)*side/180.),side-1);
    const double h=heights[j*2*side+i];
    return std::isfinite(h) ? std::optional<double>(h) : std::nullopt;
}

OrbitalGeometry::OrbitalGeometry(const OrbitalSurface& source, bool forDrawing) {
    const unsigned n=source.side;
    if(!n || n>256 || source.heights.size()!=2ULL*n*n)
        throw std::invalid_argument("invalid orbital height grid");
    // Curvature tessellation stays independent of the resolution of the measured volume.
    const unsigned subdivisions=(96+n-1)/n, segments=n*subdivisions;
    vertices.reserve(8ULL*segments*segments);
    coords.reserve(vertices.capacity());
    const auto height=[&](unsigned col,unsigned row) {
        return source.heights[(row/subdivisions)*2*n+(col%(2*segments))/subdivisions];
    };
    // Triangles are accumulated per source column so the final index order can
    // be height-sorted (low columns first). At orbital zoom this lets the
    // early depth test reject the hidden fills of tall continental columns
    // instead of shading them first and overdrawing everything in front.
    std::vector<std::vector<uint32_t>> columnElements(2ULL*n*n);
    const auto heightAt=[&](unsigned col,unsigned row) {
        return source.heights[row*2*n+(col%(2*n))];
    };
    const auto append=[&](unsigned x,unsigned y,double h) {
        const double u=double(x)/(2*segments),v=double(y)/segments;
        coords.emplace_back(float(u),float(v));
        auto p=nativegeo::geodeticToECEF(90-180*v,u*360-180,h);
        // cos(pi/2) and sin(pi) leave microscopic cracks at the shared axes.
        if(y==0||y==segments)p.x=p.y=0.;
        if(x==0||x==2*segments)p.y=0.;
        vertices.emplace_back(p);
        if(forDrawing)normals.emplace_back(nativegeo::geoUp(90-180*v,u*360-180));
    };
    for(unsigned row=0;row<segments;++row) for(unsigned col=0;col<2*segments;++col) {
        const double h=height(col,row);
        if(!std::isfinite(h)) continue;
        const auto first=uint32_t(vertices.size());
        append(col,row,h);append(col+1,row,h);
        append(col,row+1,h);append(col+1,row+1,h);
        auto& out=columnElements[(row/subdivisions)*2*n+(col/subdivisions)%(2*n)];
        if(row!=0) out.insert(out.end(),{first,first+2,first+1});
        if(row+1!=segments) out.insert(out.end(),{first+1,first+2,first+3});
        // Join unequal column tops once at each shared boundary, including the date line.
        auto wall=[&](uint32_t a,uint32_t b,unsigned ax,unsigned ay,unsigned bx,unsigned by,double neighbour) {
            if(!std::isfinite(neighbour) || h==neighbour) return;
            uint32_t next=vertices.size();
            append(ax,ay,neighbour);append(bx,by,neighbour);
            // Wall vertices need their own geometric normals. Reusing the
            // cap normals incorrectly illuminates vertical cliffs as ground.
            if(!forDrawing) {
                out.insert(out.end(),{a,b,next+1,a,next+1,next});
                return;
            }
            const auto normal=glm::normalize(glm::cross(vertices[b]-vertices[a],vertices[next+1]-vertices[a]));
            const auto topA=uint32_t(vertices.size());vertices.push_back(vertices[a]);coords.push_back(coords[a]);normals.push_back(normal);
            const auto topB=uint32_t(vertices.size());vertices.push_back(vertices[b]);coords.push_back(coords[b]);normals.push_back(normal);
            normals[next]=normals[next+1]=normal;
            out.insert(out.end(),{topA,topB,next+1,topA,next+1,next});
        };
        wall(first+1,first+3,col+1,row,col+1,row+1,height(col+1,row));
        if(row+1<segments) wall(first+3,first+2,col+1,row+1,col,row+1,height(col,row+1));
    }
    // Emit columns ordered by ascending top height (NaN/empty columns first).
    std::vector<uint32_t> order(2ULL*n*n);
    std::iota(order.begin(),order.end(),0u);
    if(forDrawing)std::stable_sort(order.begin(),order.end(),[&](uint32_t a,uint32_t b){
        const double ha=heightAt(a%(2*n),a/(2*n)),hb=heightAt(b%(2*n),b/(2*n));
        const double va=std::isfinite(ha)?ha:-1e9,vb=std::isfinite(hb)?hb:-1e9;
        return va<vb;
    });
    elements.reserve(vertices.capacity()*3/2);
    for(const auto column:order) {
        auto& quads=columnElements[column];
        elements.insert(elements.end(),quads.begin(),quads.end());
    }
    // Adjacent columns share a conservative bound. Picking skips whole blocks
    // without relying on a renderer traversal, a depth readback or a device.
    if(forDrawing)return;
    constexpr uint32_t blockSize=3*64;
    for(uint32_t i=0;i<elements.size();i+=blockSize) {
        const auto p=vertices[elements[i]];
        Block block{p,p,i,std::min(i+blockSize,uint32_t(elements.size()))};
        for(uint32_t j=i+1;j<block.end;++j) {
            const auto& v=vertices[elements[j]];
            block.lo=glm::min(block.lo,v);
            block.hi=glm::max(block.hi,v);
        }
        blocks_.push_back(block);
    }
}
bool OrbitalGeometry::intersect(const glm::dvec3& origin,const glm::dvec3& direction,
                                const std::array<glm::vec4,2>& windows,glm::dvec3& hit) const {
    if(!std::isfinite(glm::dot(origin,origin))||!std::isfinite(glm::dot(direction,direction))||
       glm::dot(direction,direction)<1e-24)return false;
    const auto ray=glm::normalize(direction);
    double best=1e8;
    bool found=false;
    for(const auto& block:blocks_) {
        double near=0.,far=best;
        for(int k=0;k<3;++k) {
            if(ray[k]==0.) {
                if(origin[k]<block.lo[k]||origin[k]>block.hi[k]){far=-1.;break;}
                continue;
            }
            const auto a=(block.lo[k]-origin[k])/ray[k],b=(block.hi[k]-origin[k])/ray[k];
            near=std::max(near,std::min(a,b));
            far=std::min(far,std::max(a,b));
            if(near>far)break;
        }
        if(near>far)continue;
        for(uint32_t i=block.first;i<block.end;i+=3) {
            const auto a=elements[i],b=elements[i+1],c=elements[i+2];
            const glm::dvec3 p(vertices[a]);
            const auto e=glm::dvec3(vertices[b])-p,f=glm::dvec3(vertices[c])-p;
            const auto h=glm::cross(ray,f);
            const double det=glm::dot(e,h);
            if(std::abs(det)<1e-12)continue;
            const auto q=origin-p;
            const double u=glm::dot(q,h)/det;
            constexpr double eps=1e-12;
            if(u < -eps || u>1.+eps)continue;
            const auto r=glm::cross(q,e);
            const double v=glm::dot(ray,r)/det;
            if(v < -eps || u+v>1.+eps)continue;
            const double t=glm::dot(f,r)/det;
            if(t<0.||t>best)continue;
            const auto uv=glm::dvec2(coords[a])*(1.-u-v)+glm::dvec2(coords[b])*u+glm::dvec2(coords[c])*v;
            if(std::any_of(windows.begin(),windows.end(),[&](const auto& w){
                const double x=uv.x-w.x;
                return x-std::floor(x)<w.y && uv.y>=w.z && uv.y<w.w;
            }))continue;
            best=t;
            found=true;
        }
    }
    if(found)hit=origin+best*ray;
    return found;
}
}
