#include "NativeModelBake.h"
#include <filesystem>
#include <cctype>
#include "ImportedVoxelMesh.h"
#include "VoxelSourceSurface.h"
#include <glm/gtc/matrix_transform.hpp>

namespace vsgraysim::earth::detail {
// Closest point barycentrics, including all triangle edge/vertex regions.
glm::dvec3 closestWeights(const glm::dvec3& p,const glm::dvec3& a,const glm::dvec3& b,const glm::dvec3& c) {
    const auto ab=b-a,ac=c-a,ap=p-a;const double d1=glm::dot(ab,ap),d2=glm::dot(ac,ap);
    if(d1<=0&&d2<=0)return {1,0,0};
    const auto bp=p-b;const double d3=glm::dot(ab,bp),d4=glm::dot(ac,bp);if(d3>=0&&d4<=d3)return {0,1,0};
    const double vc=d1*d4-d3*d2;if(vc<=0&&d1>=0&&d3<=0){double v=d1/(d1-d3);return {1-v,v,0};}
    const auto cp=p-c;const double d5=glm::dot(ab,cp),d6=glm::dot(ac,cp);if(d6>=0&&d5<=d6)return {0,0,1};
    const double vb=d5*d2-d1*d6;if(vb<=0&&d2>=0&&d6<=0){double w=d2/(d2-d6);return {1-w,0,w};}
    const double va=d3*d6-d5*d4;if(va<=0&&(d4-d3)>=0&&(d5-d6)>=0){double w=(d4-d3)/((d4-d3)+(d5-d6));return {0,1-w,w};}
    const double den=1/(va+vb+vc),v=vb*den,w=vc*den;return {1-v-w,v,w};
}
/// Complete 13-axis separating-axis triangle/box test.
bool triangleAabb(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c,
                  const glm::dvec3& boxMin, const glm::dvec3& boxMax) {
    // Early reject: triangle completely outside the box on any axis.
    const double amin = std::min({a.x,b.x,c.x}), amax = std::max({a.x,b.x,c.x});
    const double bmin = std::min({a.y,b.y,c.y}), bmax = std::max({a.y,b.y,c.y});
    const double cmin = std::min({a.z,b.z,c.z}), cmax = std::max({a.z,b.z,c.z});
    if (amax < boxMin.x || amin > boxMax.x) return false;
    if (bmax < boxMin.y || bmin > boxMax.y) return false;
    if (cmax < boxMin.z || cmin > boxMax.z) return false;
    // Early accept: any vertex inside the box.
    for (const auto& p : {a, b, c})
        if (p.x >= boxMin.x && p.x <= boxMax.x &&
            p.y >= boxMin.y && p.y <= boxMax.y &&
            p.z >= boxMin.z && p.z <= boxMax.z) return true;
    // Separating-axis test on the 13 SAT axes.
    const glm::dvec3 centre = (boxMin + boxMax) * 0.5;
    const glm::dvec3 half = (boxMax - boxMin) * 0.5;
    const glm::dvec3 v0 = a - centre, v1 = b - centre, v2 = c - centre;
    const glm::dvec3 e0 = v1 - v0, e1 = v2 - v1, e2 = v0 - v2;
    const glm::dvec3 axes[13] = {
        {1,0,0},{0,1,0},{0,0,1},
        glm::cross(e0,{1,0,0}),glm::cross(e0,{0,1,0}),glm::cross(e0,{0,0,1}),
        glm::cross(e1,{1,0,0}),glm::cross(e1,{0,1,0}),glm::cross(e1,{0,0,1}),
        glm::cross(e2,{1,0,0}),glm::cross(e2,{0,1,0}),glm::cross(e2,{0,0,1}),
        glm::cross(e0,e1),
    };
    for (const auto& axis : axes) {
        const double l = glm::length(axis);
        if (l < 1e-12) continue;
        const glm::dvec3 n = axis / l;
        const double r = half.x*std::abs(n.x) + half.y*std::abs(n.y) + half.z*std::abs(n.z);
        const double p0 = glm::dot(v0, n), p1 = glm::dot(v1, n), p2 = glm::dot(v2, n);
        const double mn = std::min({p0,p1,p2}), mx = std::max({p0,p1,p2});
        if (mn > r || mx < -r) return false;
    }
    return true;
}

glm::dmat4 voxelImportTransform(const VoxelModelConfig& config) {
    if(config.maxDimension<1||config.maxDimension>512||!std::isfinite(config.voxelSize)||config.voxelSize<0||
       !std::isfinite(config.margin)||config.margin<0||!std::isfinite(config.unitsToMetres)||config.unitsToMetres<=0||
       (config.upAxis!="y"&&config.upAxis!="z")||config.workers<1||config.workers>8||
       config.sourceAtlasTile<4||config.sourceAtlasTile>VoxelSurfaceAppearance::maxSourceTileSize)
        throw std::invalid_argument("invalid voxel model configuration");
    auto conversion=glm::scale(glm::dmat4(1.),glm::dvec3(config.unitsToMetres));
    if(config.upAxis=="z")conversion=glm::rotate(conversion,-glm::half_pi<double>(),glm::dvec3(1,0,0));
    return conversion;
}

NativeModelBake bakeMesh(const detail::ImportedVoxelMesh& collector, const VoxelModelConfig& config) {
    if (collector.triangles_.empty() || collector.triangles_.size()%3 ||
        collector.triangles_.size()!=collector.attributes.size() || collector.bounds.min.x > collector.bounds.max.x)
        throw std::runtime_error("voxel bake requires complete triangles with material data");
    std::optional<detail::VoxelDisplayGlassMap> displayGlass;
    if (config.displayGlass) {
        displayGlass.emplace(*config.displayGlass);
        const auto* image = collector.attributes.front().image.get();
        if (!image || int(image->width)!=displayGlass->width || int(image->height)!=displayGlass->height ||
            std::any_of(collector.attributes.begin(), collector.attributes.end(), [&](const auto& vertex) {
                return vertex.image.get()!=image;
            })) throw std::runtime_error("display glass mask requires one matching source base-color atlas");
    }

    const glm::dvec3 min = collector.bounds.min - glm::dvec3(config.margin, config.margin, config.margin);
    const glm::dvec3 max = collector.bounds.max + glm::dvec3(config.margin, config.margin, config.margin);
    const glm::dvec3 extent = max - min;
    const double maxDim = std::max({extent.x, extent.y, extent.z});
    if (maxDim <= 0) throw std::runtime_error("voxelizeMesh: degenerate model bounds");

    double cell = config.voxelSize > 0 ? config.voxelSize
        : maxDim / std::max(1, config.maxDimension);
    // Automatic quality requests are upper bounds. Pick the finest isotropic
    // grid that fits the existing 4M-cell budget; explicit metre sizes stay exact.
    if(config.voxelSize==0)for(int detail=config.maxDimension;detail>=1;--detail) {
        const double candidate=maxDim/detail;
        const double count=std::ceil(extent.x/candidate)*std::ceil(extent.y/candidate)*std::ceil(extent.z/candidate);
        if(count<=4'000'000){cell=candidate;break;}
    }
    if(!std::isfinite(cell)||cell<=0||maxDim/cell>4'000'000)throw std::invalid_argument("invalid voxel model cell size");
    const int nx = std::max(1, int(std::ceil(extent.x / cell)));
    const int ny = std::max(1, int(std::ceil(extent.y / cell)));
    const int nz = std::max(1, int(std::ceil(extent.z / cell)));
    if (int64_t(nx) * ny * nz > 4'000'000) throw std::runtime_error("voxel model exceeds 4M cells");

    const size_t volume=size_t(nx)*ny*nz;
    std::vector<bool> occupied(volume,false);
    struct Candidate {size_t triangle;double score;};
    std::map<uint64_t,Candidate> candidates;
    std::map<uint64_t,Candidate> cornerCandidates;
    std::vector<detail::SourcePatch> sourcePatches;size_t sourceVertices=0;
    auto index=[&](int x,int y,int z){return (size_t(z)*ny+y)*nx+x;};
    // Rasterize each triangle only into its bounded cell range. Testing all
    // mesh triangles against every empty voxel scales poorly on real assets.
    for(size_t i=0;i+2<collector.triangles_.size();i+=3) {
        const auto& a=collector.triangles_[i];const auto& b=collector.triangles_[i+1];const auto& c=collector.triangles_[i+2];
        if(glm::length(glm::cross(b-a,c-a))<1e-15)continue;
        int lo[3],hi[3];const int dims[3]={nx,ny,nz};
        for(int axis=0;axis<3;++axis) {
            lo[axis]=std::clamp(int(std::ceil((std::min({a[axis],b[axis],c[axis]})-min[axis])/cell))-1,0,dims[axis]-1);
            hi[axis]=std::clamp(int(std::floor((std::max({a[axis],b[axis],c[axis]})-min[axis])/cell)),0,dims[axis]-1);
        }
        for(int z=lo[2];z<=hi[2];++z)for(int y=lo[1];y<=hi[1];++y)for(int x=lo[0];x<=hi[0];++x) {
            const auto at=index(x,y,z);
            const auto boxMin=min+glm::dvec3(x,y,z)*cell;
            if(!triangleAabb(a,b,c,boxMin,boxMin+glm::dvec3(cell,cell,cell)))continue;
            occupied[at]=true;
            if(config.sourceSurface){
                auto polygon=detail::clipSourceTriangle(a,b,c,boxMin,cell);
                bool duplicate=false;for(int axis=0;axis<3;++axis)if((axis==0?x:axis==1?y:z)>0&&!polygon.empty()&&std::all_of(polygon.begin(),polygon.end(),[&](const auto& p){return std::abs(p[axis]-boxMin[axis])<cell*1e-11;}))duplicate=true;
                if(!duplicate&&!polygon.empty()){sourceVertices+=polygon.size();if(sourceVertices>8'000'000)throw std::runtime_error("source surface preparation exceeds bounded 8M clipping vertices");sourcePatches.push_back({uint32_t(at),i,std::move(polygon)});}
                continue;
            }
            if(!collector.attributes[i].present)continue;
            const auto n=glm::normalize(glm::cross(b-a,c-a));
            for(int dz=0;dz<2;++dz)for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx) {
                const auto p=min+glm::dvec3(x+dx,y+dy,z+dz)*cell;const auto w=closestWeights(p,a,b,c);const auto nearest=a*w.x+b*w.y+c*w.z;
                const auto key=(uint64_t(z+dz)*(ny+1)+y+dy)*(nx+1)+x+dx;const double score=glm::length(p-nearest);
                auto found=cornerCandidates.find(key);if(found==cornerCandidates.end()||score<found->second.score)cornerCandidates[key]={i,score};
            }
            for(int face=0;face<6;++face) {
                auto centre=boxMin+glm::dvec3(cell*.5,cell*.5,cell*.5);centre[face/2]+=(face%2?1:-1)*cell*.5;
                const auto e0=b-a,e1=c-a,d=centre-a;
                const double aa=glm::dot(e0,e0),ab=glm::dot(e0,e1),bb=glm::dot(e1,e1),den=aa*bb-ab*ab;
                double w1=(bb*glm::dot(d,e0)-ab*glm::dot(d,e1))/den,w2=(aa*glm::dot(d,e1)-ab*glm::dot(d,e0))/den;
                double w0=std::max(0.,1-w1-w2);w1=std::max(0.,w1);w2=std::max(0.,w2);const double total=w0+w1+w2;
                const auto closest=(a*w0+b*w1+c*w2)/total;
                const double score=glm::length(centre-closest)+cell*(1.-std::abs(n[face/2]))*.15;
                const uint64_t key=uint64_t(at)*6+face;auto old=candidates.find(key);
                if(old==candidates.end()||score<old->second.score)candidates[key]={i,score};
            }
        }
    }
    if(config.fillInterior) {
        std::vector<bool> outside(volume,false);std::vector<size_t> queue;
        auto visit=[&](int x,int y,int z){
            if(x<0||y<0||z<0||x>=nx||y>=ny||z>=nz)return;
            const auto at=index(x,y,z);if(occupied[at]||outside[at])return;
            outside[at]=true;queue.push_back(at);
        };
        for(int z=0;z<nz;++z)for(int y=0;y<ny;++y){visit(0,y,z);visit(nx-1,y,z);}
        for(int z=0;z<nz;++z)for(int x=0;x<nx;++x){visit(x,0,z);visit(x,ny-1,z);}
        for(int y=0;y<ny;++y)for(int x=0;x<nx;++x){visit(x,y,0);visit(x,y,nz-1);}
        for(size_t head=0;head<queue.size();++head) {
            const auto at=queue[head];const int x=at%nx,y=(at/nx)%ny,z=at/(size_t(nx)*ny);
            visit(x-1,y,z);visit(x+1,y,z);visit(x,y-1,z);visit(x,y+1,z);visit(x,y,z-1);visit(x,y,z+1);
        }
        for(size_t at=0;at<volume;++at)if(!outside[at])occupied[at]=true;
    }
    const size_t count=std::count(occupied.begin(),occupied.end(),true);
    if(!count)throw std::runtime_error("voxelizeMesh: no nondegenerate triangles");
    NativeModelBake result;

    if(config.sourceSurface){
        // The original appearance contract stores exterior paint, not rooms
        // buried within solid filled occupancy. Preserve all patches in the
        // one-cell exterior neighbourhood, including diagonal thin features.
        sourcePatches.erase(std::remove_if(sourcePatches.begin(),sourcePatches.end(),[&](const auto& p){int x=p.cell%nx,y=p.cell/nx%ny,z=p.cell/(size_t(nx)*ny);for(int dz=-1;dz<=1;++dz)for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){int a=x+dx,b=y+dy,c=z+dz;if(a<0||b<0||c<0||a>=nx||b>=ny||c>=nz||!occupied[index(a,b,c)])return false;}return true;}),sourcePatches.end());
    }
    if(config.sourceSurface)result.appearance=detail::sourceAppearance(collector,std::move(sourcePatches),min,cell,{nx,ny,nz},occupied,config.workers,int(config.sourceAtlasTile),displayGlass?&*displayGlass:nullptr);
    else if(!candidates.empty()) {
        auto appearance=std::make_shared<VoxelSurfaceAppearance>();appearance->origin=min;appearance->cellSize=cell;appearance->dimensions={nx,ny,nz};
        // Keep ONLY original exterior faces. New fracture cuts reveal neutral material.
        for(auto it=candidates.begin();it!=candidates.end();) {
            const auto at=it->first/6;const int face=it->first%6;
            int p[3]={int(at%nx),int(at/nx%ny),int(at/(size_t(nx)*ny))};p[face/2]+=face%2?1:-1;
            if(p[0]>=0&&p[1]>=0&&p[2]>=0&&p[0]<nx&&p[1]<ny&&p[2]<nz&&occupied[index(p[0],p[1],p[2])])it=candidates.erase(it);else ++it;
        }
        // Only exterior corners are moved. A shared grid-corner key ensures
        // neighbouring quads and later fracture cuts agree exactly on their seam.
        for(const auto& [key,candidate]:candidates) {
            const auto at=key/6;const int face=key%6,axis=face/2,side=face%2?1:-1;
            int corner[3]={int(at%nx),int(at/nx%ny),int(at/(size_t(nx)*ny))};if(side>0)++corner[axis];
            int u=(axis+1)%3,v=(axis+2)%3;if(side<0)std::swap(u,v);
            for(const auto& offset:std::array<std::array<int,2>,4>{{{0,0},{1,0},{1,1},{0,1}}}) {
                int p[3]={corner[0],corner[1],corner[2]};p[u]+=offset[0];p[v]+=offset[1];const auto id=appearance->cornerKey(p[0],p[1],p[2]);
                const auto found=cornerCandidates.find(id);if(found==cornerCandidates.end())continue;
                const size_t i=found->second.triangle;const auto a=collector.triangles_[i],b=collector.triangles_[i+1],c=collector.triangles_[i+2];
                const auto point=min+glm::dvec3(p[0],p[1],p[2])*cell,w=closestWeights(point,a,b,c);
                auto normal=collector.attributes[i].normal*float(w.x)+collector.attributes[i+1].normal*float(w.y)+collector.attributes[i+2].normal*float(w.z);
                if(glm::length(normal)<1e-8)normal=glm::vec3(glm::normalize(glm::cross(b-a,c-a)));
                appearance->corners[id]={a*w.x+b*w.y+c*w.z,glm::normalize(normal)};
            }
        }
        const int tile=VoxelSurfaceAppearance::tileSize;
        const uint32_t columns=uint32_t(std::ceil(std::sqrt(candidates.size()+1.)));
        appearance->width=columns*tile;appearance->height=uint32_t((candidates.size()+1+columns-1)/columns)*tile;
        if(uint64_t(appearance->width)*appearance->height*4>64*1024*1024)throw std::runtime_error("target surface atlas exceeds 64 MiB");
        appearance->rgba.resize(size_t(appearance->width)*appearance->height*4);
        for(size_t p=0;p<appearance->rgba.size();p+=4){appearance->rgba[p]=74;appearance->rgba[p+1]=77;appearance->rgba[p+2]=80;appearance->rgba[p+3]=255;}
        appearance->mr_rgba.resize(appearance->rgba.size());
        const bool hasNormal=std::any_of(collector.attributes.begin(),collector.attributes.end(),[](const auto& a){
            return a.normalImage||a.specularImage||a.specularStrength!=1.f;
        });
        if(hasNormal)appearance->normal_rgba.resize(appearance->rgba.size());
        const bool hasEmission=std::any_of(collector.attributes.begin(),collector.attributes.end(),[](const auto& a){return glm::length(a.emissive)>0;});if(hasEmission)appearance->emissive_rgba.resize(appearance->rgba.size(),0);
        appearance->hdrEmission=hasEmission&&std::any_of(collector.attributes.begin(),collector.attributes.end(),
            [](const auto& a){return detail::highEmission(a.emissive);});
        for(size_t p=0;p<appearance->rgba.size();p+=4) {
            appearance->mr_rgba[p]=255;appearance->mr_rgba[p+1]=204;appearance->mr_rgba[p+2]=178;appearance->mr_rgba[p+3]=255;
            if(hasNormal){appearance->normal_rgba[p]=128;appearance->normal_rgba[p+1]=128;appearance->normal_rgba[p+2]=255;appearance->normal_rgba[p+3]=255;}
        }
        uint32_t slot=1;
        for(const auto& [key,candidate]:candidates) {
            appearance->faceTiles[key]=slot;
            const auto at=key/6;const int face=key%6,axis=face/2,side=face%2?1:-1;
            int corner[3]={int(at%nx),int(at/nx%ny),int(at/(size_t(nx)*ny))};if(side>0)++corner[axis];
            int u=(axis+1)%3,v=(axis+2)%3;if(side<0)std::swap(u,v);
            const auto i=candidate.triangle;const auto a=collector.triangles_[i],e0=collector.triangles_[i+1]-a,e1=collector.triangles_[i+2]-a;
            const double aa=glm::dot(e0,e0),ab=glm::dot(e0,e1),bb=glm::dot(e1,e1),den=aa*bb-ab*ab;
            // These four canonical positions are constant over the entire
            // atlas tile. Resolve source corners once, preserving every texel
            // while avoiding four tree lookups per sample on detailed assets.
            auto p0=min+glm::dvec3(corner[0],corner[1],corner[2])*cell;std::array<glm::dvec3,4> points{p0,p0,p0,p0};
            points[1][u]+=cell;points[2][u]+=cell;points[2][v]+=cell;points[3][v]+=cell;
            for(auto& p:points)if(const auto* source=appearance->corner(p))p=source->position;
            for(int y=0;y<tile;++y)for(int x=0;x<tile;++x) {
                const double su=std::clamp((x-.5)/8.,0.,1.),sv=std::clamp((y-.5)/8.,0.,1.);
                const auto p=points[0]*((1-su)*(1-sv))+points[1]*(su*(1-sv))+points[2]*(su*sv)+points[3]*((1-su)*sv);
                const auto weights3=closestWeights(p,a,a+e0,a+e1);float weights[3]={float(weights3.x),float(weights3.y),float(weights3.z)};glm::vec2 uv{};glm::vec4 color{};
                for(int j=0;j<3;++j){uv+=collector.attributes[i+j].uv*weights[j];color+=collector.attributes[i+j].color*weights[j];}
                const auto& attr=collector.attributes[i];
                const auto sampled=detail::sampleRenderTexture(attr.image.get(),uv,attr.baseEncoding);
                const size_t dest=4*(size_t(slot/columns*tile+y)*appearance->width+slot%columns*tile+x);
                for(int j=0;j<3;++j)appearance->rgba[dest+j]=detail::srgbByte(sampled[j]*color[j]);
                appearance->rgba[dest+3]=detail::atlasOpacity(sampled.a*color.a,attr.blend,attr.alphaCutoff);
                if(hasEmission){
                    const auto texture=detail::sampleRenderTexture(attr.emissionImage.get(),uv,attr.emissionEncoding);
                    detail::bakeEmission(appearance->emissive_rgba.data()+dest,
                        {attr.emissive.r*texture.r,attr.emissive.g*texture.g,attr.emissive.b*texture.b},appearance->hdrEmission);
                }
                const auto mr=detail::sampleRenderTexture(attr.mrImage.get(),uv,detail::TextureEncoding::Data);
                const float ao=attr.occlusionImage && attr.occlusionImage==attr.mrImage ?
                    mr.r : detail::sampleRenderTexture(attr.occlusionImage.get(),uv,detail::TextureEncoding::Data).r;
                appearance->mr_rgba[dest]=detail::atlasOcclusion(ao,attr.occlusionStrength);
                appearance->mr_rgba[dest+1]=detail::unormByte(std::max(attr.roughness*mr.g,.04f));
                appearance->mr_rgba[dest+2]=detail::unormByte(attr.metallic*mr.b);
                appearance->mr_rgba[dest+3]=detail::atlasFinish(attr.blend,attr.transmission);
                if(hasNormal)appearance->normal_rgba[dest+3]=detail::unormByte(attr.specularStrength*
                    detail::sampleRenderTexture(attr.specularImage.get(),uv,detail::TextureEncoding::Data).a);
                if(attr.normalImage) {
                    const auto sample=detail::sampleRenderTexture(attr.normalImage.get(),uv,detail::TextureEncoding::Data);
                    auto n=glm::dvec3(attr.normal)*double(weights[0])+glm::dvec3(collector.attributes[i+1].normal)*double(weights[1])+glm::dvec3(collector.attributes[i+2].normal)*double(weights[2]);
                    if(glm::length(n)<1e-8)n=glm::cross(e0,e1);n=glm::normalize(n);
                    const auto duv0=collector.attributes[i+1].uv-attr.uv,duv1=collector.attributes[i+2].uv-attr.uv;
                    const auto tangent=attr.tangent*weights[0]+collector.attributes[i+1].tangent*weights[1]+
                        collector.attributes[i+2].tangent*weights[2];
                    const auto world=detail::applySourceNormal(n,e0,e1,duv0,duv1,sample,tangent,attr.normalScale);
                    auto t=points[1]-points[0];t-=n*glm::dot(t,n);
                    if(glm::length(t)<1e-8)continue;
                    t=glm::normalize(t);
                    const auto b=-glm::normalize(glm::cross(n,t));
                    const glm::dvec3 encoded(glm::dot(world,t),glm::dot(world,b),glm::dot(world,n));
                    for(int c=0;c<3;++c)appearance->normal_rgba[dest+c]=detail::unormByte(encoded[c]*.5+.5);
                }
            }
            ++slot;
        }
        result.appearance=std::move(appearance);
    }
    result.occupied=std::move(occupied);
    result.origin = min;
    result.cellSize = cell;
    result.nx = nx; result.ny = ny; result.nz = nz;
    result.occupiedCount = count;
    return result;
}

}

namespace vsgraysim::earth {
NativeModelBake bakeNativeFile(const std::string& path,const VoxelModelConfig& config) {
    detail::ImportedVoxelMesh input;
    const auto source=voxelMeshSourcePath(path);
    auto extension=std::filesystem::path(source).extension().string();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
    if(config.displayGlass&&(!config.sourceSurface||extension!=".obj"))
        throw std::invalid_argument("display glass mask requires a source-clipped OBJ file");
    detail::streamModel(source,detail::voxelImportTransform(config),
        [&](const auto& p,const auto& material){input.add(p,material);});
    return detail::bakeMesh(input,config);
}
}
