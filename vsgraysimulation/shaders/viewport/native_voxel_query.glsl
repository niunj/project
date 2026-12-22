#ifndef NATIVE_VOXEL_QUERY_GLSL
#define NATIVE_VOXEL_QUERY_GLSL

struct SolidInstance {
    mat4 inversePose;
    mat4 pose;
    mat4 previousClip;
    vec4 originCell;
    uvec4 dimensions; // local cells and brick directory entry
    uvec4 flags;      // Object ID, terrain, color tile base and path flags.
    vec4 glassAbsorption;
    vec4 glassOptics;
};

struct SolidCell {
    uint rgba;
    uint normal;
    uint surface;
    float plane;
    uint shadingNormal;
    uint emission;
};

const uint solidColorPatch = 64u << 24u;

struct SolidPatch {
    uvec2 coverage;
    uint bounds;
    uint continuation;
    uint firstLayer;
    uint projectionAndCount;
};

vec3 nativeSolidEmission(uint radiance) {
    if(radiance==0u)return vec3(0);
    return vec3(radiance&511u,(radiance>>9)&511u,(radiance>>18)&511u)*exp2(float(radiance>>27)-24.0);
}

vec3 nativeSolidCellEmission(SolidCell material) {
    return (material.surface&solidColorPatch)!=0u?vec3(0):nativeSolidEmission(material.emission);
}

struct NativePointLight {
    vec4 positionRadius;
    vec4 intensityRange;
};

layout(std430,set=NATIVE_QUERY_SET,binding=NATIVE_QUERY_VIEW_BINDING) readonly buffer SolidView {
    mat4 inverseClip;
    mat4 clip;
    vec4 eye; // w: bit-cast optional dense brick slice mask offset
    uvec4 frame;
    vec4 sectionPlane;  // Object local metres, kept side dot(n,p)>=w.
    uvec4 sectionState; // Section ID, surface directory offset, cells per bank, instance hierarchy offset.
    vec4 solarVisibility; // Sun direction and disk tangent. Zero tangent disables the view cache.
    NativePointLight lights[8];
    SolidInstance instances[];
} view;

bool nativeSolidSingleHit() {
    return view.frame.z!=0u&&(view.instances[0].flags.w&1u)!=0u;
}

uint nativeSolidPrimaryHitIndex(uint pixel) {
    return nativeSolidSingleHit()?pixel:2u*pixel;
}

layout(std430,set=NATIVE_QUERY_SET,binding=NATIVE_QUERY_DIRECTORY_BINDING)
#ifndef NATIVE_PRIMARY_SPATIAL
readonly
#endif
buffer SolidDirectory { uint entries[]; } bricks;

// first is measured in logical half-words so two sources can share a word.
uint nativeTerrainSlot(uint first,uint tile) {
    uint page=(first&0x7fffffffu)+(tile>>8u);
    return (bricks.entries[page>>1u]>>((page&1u)*16u))&65535u;
}
layout(std430,set=NATIVE_QUERY_SET,binding=NATIVE_QUERY_CELLS_BINDING)
readonly buffer SolidCells { SolidCell values[]; } cells;
#ifdef NATIVE_SOLID_BANKED
layout(std430,set=NATIVE_QUERY_SET,binding=5)
readonly buffer SolidCellsSecond { SolidCell values[]; } cellsSecond;
#endif

SolidCell nativeReadSolidCell(uint index) {
#ifdef NATIVE_SOLID_BANKED
    uint cellsPerBank=view.sectionState.z;
    if(index>=cellsPerBank)return cellsSecond.values[index-cellsPerBank];
#endif
    return cells.values[index];
}

const uint vacantBrick = 0xffffffffu;
const uint occupied = 1u;
const uint contour = 2u;
const uint glassInterface = 4u;
const uint thinInterface = 8u;
const int brickSide = 8;
const uint brickCellCount = 512u;
const float rayInfinity = 1.e30;

struct Ray {
    vec3 origin;
    vec3 direction;
};

struct Traversal {
    ivec3 cell;
    ivec3 step;
    vec3 next;
    vec3 delta;
    vec3 entryNormal;
    float distance;
};

vec3 unitOr(vec3 value, vec3 fallback) {
    float squared = dot(value,value);
    return squared > 1.e-12 ? value*inversesqrt(squared) : fallback;
}

bool intersectGrid(Ray ray, vec3 extent, inout float begin, inout float end, out vec3 entryNormal) {
    entryNormal = vec3(0);
    for (int axis = 0; axis < 3; ++axis) {
        float speed = ray.direction[axis];
        if (abs(speed) < 1.e-10) {
            if (ray.origin[axis] < 0.0 || ray.origin[axis] >= extent[axis]) return false;
            continue;
        }
        vec2 intersections = (vec2(0,extent[axis])-ray.origin[axis])/speed;
        float enter = min(intersections.x,intersections.y);
        end = min(end,max(intersections.x,intersections.y));
        if (enter > begin) {
            begin = enter;
            entryNormal = vec3(0);
            entryNormal[axis] = -sign(speed);
        }
        if (end <= begin) return false;
    }
    return true;
}

Traversal startTraversal(Ray ray, float size, ivec3 dimensions, float begin, vec3 entryNormal) {
    vec3 point = fma(ray.direction,vec3(begin),ray.origin);
    vec3 gridPoint = point/size;
    ivec3 cell = clamp(ivec3(floor(gridPoint+sign(ray.direction)*1.e-5)),ivec3(0),dimensions-1);
    Traversal walk = Traversal(cell,ivec3(0),vec3(rayInfinity),vec3(0),entryNormal,begin);
    for (int axis = 0; axis < 3; ++axis) {
        float speed = ray.direction[axis];
        if (abs(speed) < 1.e-10) continue;
        walk.step[axis] = speed > 0.0 ? 1 : -1;
        float boundary = (float(cell[axis])+float(speed>0.0))*size;
        walk.next[axis] = max(begin,begin+(boundary-point[axis])/speed);
        walk.delta[axis] = size/abs(speed);
    }
    return walk;
}

bool inside(ivec3 cell, ivec3 dimensions) {
    return all(greaterThanEqual(cell,ivec3(0)))&&all(lessThan(cell,dimensions));
}

float nextBoundary(Traversal walk) {
    return min(min(walk.next.x,walk.next.y),walk.next.z);
}

void advance(inout Traversal walk, float boundary) {
    // Edge and corner rays cross every coincident axis together. Visiting
    // zero-length side cells along those rays would create spurious hits.
    bvec3 crossed=lessThanEqual(walk.next,vec3(boundary));
    walk.cell+=mix(ivec3(0),walk.step,crossed);
    walk.next=mix(walk.next,walk.next+walk.delta,crossed);
    // Retain the X, Y, Z tie break for the shading normal.
    walk.entryNormal=-vec3(walk.step)*vec3(crossed.x,!crossed.x&&crossed.y,
                                           !crossed.x&&!crossed.y&&crossed.z);
    walk.distance = boundary;
}

SolidPatch nativeVoxelPatch(uint index) {
    SolidCell packed=nativeReadSolidCell(index);
    return SolidPatch(uvec2(packed.rgba,packed.normal),packed.surface,floatBitsToUint(packed.plane),
        packed.shadingNormal,packed.emission);
}

bool nativeVoxelPatchCovers(SolidPatch footprint,vec3 position) {
    uint axis=footprint.projectionAndCount&3u;
    vec2 uv=clamp(axis==0u?position.yz:axis==1u?position.xz:position.xy,vec2(0),vec2(1));
    vec4 bounds=unpackUnorm4x8(footprint.bounds);
    if(any(lessThan(uv,bounds.xy))||any(greaterThan(uv,bounds.zw)))return false;
    uvec2 grid=uvec2(clamp(uv*8.0,vec2(0),vec2(7)));
    uint bit=grid.y*8u+grid.x;
    return (footprint.coverage[bit>>5u]&(1u<<(bit&31u)))!=0u;
}

bool nativeVoxelContinuesAtEdge(uint segments,vec2 local) {
    uvec2 part=uvec2(clamp(local*8.0,vec2(0),vec2(7)));
    const float epsilon=.004;
    return (local.x<=epsilon&&(segments&(1u<<part.y))!=0u)||
        (local.x>=1.0-epsilon&&(segments&(1u<<(8u+part.y)))!=0u)||
        (local.y<=epsilon&&(segments&(1u<<(16u+part.x)))!=0u)||
        (local.y>=1.0-epsilon&&(segments&(1u<<(24u+part.x)))!=0u);
}

// Mirrors NativeVoxelQuery.cpp, including the nearest root of a saddle.
const uint heightPatch=128u;
vec4 nativeHeightCoefficients(SolidCell cell) {
    vec3 h=vec3(cell.normal&65535u,cell.shadingNormal&65535u,
        ((cell.normal>>16u)&255u)|((cell.shadingNormal>>8u)&65280u))/65535.0;
    return vec4(cell.plane,h.xy-cell.plane,cell.plane-h.x-h.y+h.z);
}
float nativeHeightOffset(vec4 h,vec3 p) {
    return p.y-h.x-dot(h.yz,p.xz)-h.w*p.x*p.z;
}
bool nativeHeightHit(SolidCell cell,vec3 p,vec3 stepVector,float first,float last,
                     out float distance,out vec3 normal) {
    vec4 h=nativeHeightCoefficients(cell);
    float c=nativeHeightOffset(h,p);
    float t=0.;
    if(c>0.) {
        float b=stepVector.y-dot(h.yz+h.w*p.zx,stepVector.xz);
        float a=-h.w*stepVector.x*stepVector.z;
        float discriminant=b*b-4.*a*c;
        if(discriminant<0.)return false;
        float denominator=sqrt(discriminant)-b;
        if(denominator<=0.||2.*c>denominator*1.000001)return false;
        t=min(1.,2.*c/denominator);
    }
    vec2 gradient=h.yz+h.w*(p.zx+t*stepVector.zx);
    normal=normalize(vec3(-gradient.x,1.,-gradient.y));
    distance=mix(first,last,t);
    return true;
}

bool intersectCell(Ray ray,SolidCell cell,uint flags,SolidPatch footprint,Traversal walk,float end,
                   float size,bool attributes,out float distance,out vec3 normal) {
    if ((flags&(occupied|thinInterface)) == 0u || end <= walk.distance) return false;
    bool bounded=(footprint.coverage.x|footprint.coverage.y)!=0u;
    bool thin = bounded || (flags&(thinInterface|glassInterface)) != 0u;
    // Exterior source contours own the presentation of detailed models.
    // Interior cells carry physical occupancy without a visual interface.
    if (thin&&(flags&contour)==0u) return false;
    distance = walk.distance;
    if ((flags&contour) == 0u) {
        normal=attributes?unitOr(walk.entryNormal,-unitOr(ray.direction,vec3(0,1,0))):vec3(0);
        return (flags&occupied) != 0u;
    }
    vec3 face = unitOr(walk.entryNormal,-unitOr(ray.direction,vec3(0,1,0)));
    if((flags&heightPatch)!=0u)
        return nativeHeightHit(cell,fma(ray.direction,vec3(walk.distance),ray.origin)/size-vec3(walk.cell),
            ray.direction*((end-walk.distance)/size),walk.distance,end,distance,normal);
    normal = unitOr(unpackSnorm4x8(cell.normal).xyz,face);

    vec3 centre = (vec3(walk.cell)+0.5)*size;
    vec3 start = fma(ray.direction,vec3(walk.distance),ray.origin);
    float offset = dot(normal,start-centre)-cell.plane;
    float speed = dot(normal,ray.direction);
    if (!thin && offset <= 0.0) {
        // Material behind the plane fills this voxel, including an exposed
        // side of a terrain column. The stored normal still shades the cap.
        return true;
    }
    if (abs(speed)<1.e-9 || (!thin && speed>=0.0)) return false;
    float travel = -offset/speed;
    float edgeTolerance = size*1.e-4;
    float length=end-walk.distance;
    distance=walk.distance+clamp(travel,0.0,length);
    if(travel < -edgeTolerance || travel > length+edgeTolerance) {
        float extra=max(-travel,travel-length);
        if(footprint.continuation==0u||ray.direction.y>=-.04||speed>=-.04||
           extra>.25*size||extra*-speed>.024*size)return false;
        vec3 local=fma(ray.direction,vec3(distance),ray.origin)/size-vec3(walk.cell);
        if(!nativeVoxelContinuesAtEdge(footprint.continuation,local.xz)||
           (bounded&&!nativeVoxelPatchCovers(footprint,local)))return false;
        // Sample the selected cell's chart from inside its ray interval. A
        // rounded grid-plane coordinate could otherwise wrap to its far texel.
        float inset=min(size*.001,length*.5);
        distance+=travel<0.0?inset:-inset;
        return true;
    }
    return !bounded||nativeVoxelPatchCovers(footprint,fma(ray.direction,vec3(distance),ray.origin)/size-vec3(walk.cell));
}

const uint queryOpaque = 1u;
const uint queryGlass = 2u;
const uint queryInvalidInstance = 0xffffffffu;
const uint nativeSolidCap = 16u;

struct NativeVoxelQueryHit {
    float distance;
    vec3 localNormal;
    uint instance;
    SolidCell cell;
    uint cellIndex;
};

NativeVoxelQueryHit nativeVoxelMiss(float distance) {
    return NativeVoxelQueryHit(distance,vec3(0),queryInvalidInstance,SolidCell(0,0,0,0,0,0),0u);
}

vec3 nativeVoxelWorldNormal(NativeVoxelQueryHit hit) {
    vec3 normal=hit.localNormal;
    if((view.instances[hit.instance].flags.w&2u)==0u)
        normal=transpose(mat3(view.instances[hit.instance].inversePose))*normal;
    return unitOr(normal,vec3(0,1,0));
}

uint nativeVoxelCellOffset(ivec3 coordinate) {
    return uint((coordinate.z*brickSide+coordinate.y)*brickSide+coordinate.x);
}

uint nativeVoxelBrickEntry(uint directory,ivec3 dimensions,ivec3 brick) {
    return directory+uint((brick.z*dimensions.y+brick.y)*dimensions.x+brick.x);
}

uint nativeVoxelBrickOffset(uint directory, ivec3 dimensions, ivec3 brick) {
    return bricks.entries[nativeVoxelBrickEntry(directory,dimensions,brick)];
}

const uint compactBrickFlag = 0x80000000u;

uint nativeVoxelCompactCellAddress(uint header,uint base,uint index) {
    // The directory stores 16 (mask, preceding occupied cells) pairs. Each
    // live ordinal addresses a material cell followed by its primary patch.
    uint pairIndex=header+1u+(index>>5u)*2u;
    uint mask=bricks.entries[pairIndex];
    uint bit=1u<<(index&31u);
    if((mask&bit)==0u)return vacantBrick;
    uint rank=bricks.entries[pairIndex+1u]+uint(bitCount(mask&(bit-1u)));
    return base+rank*2u;
}

uint nativeVoxelCellAddress(uint entry,uint index) {
    if(entry==vacantBrick)return vacantBrick;
    if((entry&compactBrickFlag)==0u)return entry+index;
    uint header=entry&~compactBrickFlag;
    return nativeVoxelCompactCellAddress(header,bricks.entries[header],index);
}

uint nativeVoxelDisplayAddress(uint directory,uint index) {
    return bricks.entries[directory+index/brickCellCount]+index%brickCellCount;
}

bool nativeVoxelTraceLayer(uint instance,uint address,SolidCell cell,SolidPatch footprint,Ray ray,Traversal walk,
                           float end,float size,uint accept,bool attributes,
                           inout NativeVoxelQueryHit solid,inout NativeVoxelQueryHit glass) {
    uint flags=cell.surface>>24u;
    uint kind=(flags&glassInterface)!=0u?queryGlass:queryOpaque;
    if((kind&accept)==0u)return false;
    float distance;
    vec3 normal;
    if(!intersectCell(ray,cell,flags,footprint,walk,end,size,attributes,distance,normal))return false;
    if(kind==queryGlass) {
        if(distance<glass.distance)
            glass=NativeVoxelQueryHit(distance,normal,instance,cell,address);
        return false;
    }
    if(distance>=solid.distance)return false;
    solid.distance=distance;
    solid.instance=instance;
    if(attributes) {
        solid.localNormal=normal;
        solid.cell=cell;
        solid.cellIndex=address;
    }
    return true;
}

const uint occupancySectionBit = 0x80000000u;
bool nativeSectionOccupancy() {
    return (view.sectionState.x&occupancySectionBit)!=0u;
}

bool nativeVoxelSample(uint instance,vec3 point,out SolidCell cell,out uint cellIndex,bool occupancyOnly) {
    float size = view.instances[instance].originCell.w;
    uvec4 instanceDimensions=view.instances[instance].dimensions;
    ivec3 dimensions = ivec3(instanceDimensions.xyz);
    ivec3 coordinate = ivec3(floor(point/size));
    if (!inside(coordinate,dimensions)) return false;
    ivec3 brick = coordinate/brickSide;
    uint offset = nativeVoxelBrickOffset(instanceDimensions.w,(dimensions+brickSide-1)/brickSide,brick);
    cellIndex=nativeVoxelCellAddress(offset,nativeVoxelCellOffset(coordinate-brick*brickSide));
    if (cellIndex==vacantBrick) return false;
    cell = nativeReadSolidCell(cellIndex);
    uint flags = cell.surface>>24;
    if ((flags&occupied)==0u) return false;
    if (occupancyOnly) return true;
    if ((flags&(thinInterface|glassInterface))!=0u) return false;
    if ((flags&contour)==0u) return true;
    if((flags&heightPatch)!=0u)
        return nativeHeightOffset(nativeHeightCoefficients(cell),point/size-vec3(coordinate))<=0.;
    vec3 normal = unitOr(unpackSnorm4x8(cell.normal).xyz,vec3(0,1,0));
    return dot(normal,point-(vec3(coordinate)+.5)*size)<=cell.plane;
}

bool nativeVoxelSample(uint instance,vec3 point,out SolidCell cell,out uint cellIndex) {
    return nativeVoxelSample(instance,point,cell,cellIndex,false);
}

// Skip contiguous vacant bricks along a single axis. Stop before a
// transverse boundary so the regular DDA retains its edge/tie rules.
void skipVacantBricks(inout Traversal walk,uint runs,float end) {
    int a=walk.next.x<=min(walk.next.y,walk.next.z)?0:(walk.next.y<=walk.next.z?1:2);
    uint run=(runs>>(10*a+5*int(walk.step[a]>0)))&31u;
    if(run==0u)return;
    float stop=min(end,min(walk.next[(a+1)%3],walk.next[(a+2)%3]));
    float available=(stop-walk.next[a])/max(walk.delta[a],1.e-20);
    int count=int(clamp(floor(available-.0001),0.,float(run)));
    walk.next[a]+=float(count)*walk.delta[a];
    walk.cell[a]+=count*walk.step[a];
}

void nativeVoxelTraceInstance(uint instance, Ray worldRay, float minimum, float maximum,
                              uint accept, bool section,bool attributes,bool anyHit,
                              inout NativeVoxelQueryHit solid, inout NativeVoxelQueryHit glass) {
    vec4 originCell=view.instances[instance].originCell;
    uvec4 instanceDimensions=view.instances[instance].dimensions;
    float size = originCell.w;
    ivec3 dimensions = ivec3(instanceDimensions.xyz);
    if (size<=0.0 || any(lessThanEqual(dimensions,ivec3(0)))) return;
    Ray ray=worldRay;
#ifdef NATIVE_PRIMARY_SPATIAL
    if((cameraCoverage[view.instances[instance].flags.w>>2u]&65535u)==0u)return;
#endif
    if((view.instances[instance].flags.w&2u)==0u) {
        mat4 inversePose=view.instances[instance].inversePose;
        ray=Ray((inversePose*vec4(worldRay.origin,1)).xyz,(inversePose*vec4(worldRay.direction,0)).xyz);
    }
    ray.origin-=originCell.xyz;
    float begin = minimum;
    float end = (accept&queryOpaque)!=0u ? min(maximum,solid.distance) : min(maximum,glass.distance);
    vec3 entry;
    if (!intersectGrid(ray,vec3(dimensions)*size,begin,end,entry)) return;

    if (section && view.instances[instance].flags.x==(view.sectionState.x&~occupancySectionBit)) {
        vec3 normal = view.sectionPlane.xyz;
        float side = dot(normal,ray.origin+originCell.xyz)-view.sectionPlane.w;
        float speed = dot(normal,ray.direction);
        if (abs(speed)<=1.e-10) {
            if (side<0.0) return;
        } else {
            float cut = -side/speed;
            if ((accept&queryOpaque)!=0u && cut>=begin && cut<end) {
                SolidCell cap;
                uint capCell;
                vec3 insidePoint = fma(ray.direction,vec3(cut),ray.origin);
                // Reproject onto the local plane before selecting the retained
                // cell. A distant camera otherwise jitters across exact grid cuts.
                insidePoint+=normal*(view.sectionPlane.w-dot(normal,insidePoint+originCell.xyz)+size*1.e-4);
                if (nativeVoxelSample(instance,insidePoint,cap,capCell,nativeSectionOccupancy())) {
                    cap.surface |= nativeSolidCap<<24;
                    cap.shadingNormal = packSnorm4x8(vec4(-normal,0));
                    cap.emission=0u;
                    solid = NativeVoxelQueryHit(cut,-normal,instance,cap,capCell);
                    end = cut;
                }
            }
            if (speed>0.0 && cut>begin) {
                begin=cut;
                entry=-normal;
            } else if (speed<0.0) {
                end=min(end,cut);
            }
            if (end<=begin) return;
        }
    }

    ivec3 brickDimensions = (dimensions+brickSide-1)/brickSide;
    float brickSize = float(brickSide)*size;
    Traversal brick = startTraversal(ray,brickSize,brickDimensions,begin,entry);
    int maxBricks = brickDimensions.x+brickDimensions.y+brickDimensions.z;
    for (int b = 0; b < maxBricks && inside(brick.cell,brickDimensions) && brick.distance < end; ++b) {
        float boundary = nextBoundary(brick);
        float brickEnd = min(boundary,end);
        uint directoryEntry=nativeVoxelBrickEntry(instanceDimensions.w,brickDimensions,brick.cell);
        uint directoryValue=bricks.entries[directoryEntry];
        uint maskTable=floatBitsToUint(view.eye.w);
        uint bounds=maskTable==0u?0xffffffu:bricks.entries[maskTable+directoryEntry];
        if(directoryValue==vacantBrick&&maskTable!=0u&&bounds!=0u) {
            skipVacantBricks(brick,bounds,end);
            boundary=nextBoundary(brick);
        }
        uint roof=directoryValue==vacantBrick?0u:bounds>>24u;
        float lowY=0.;
        if(roof!=0u) {
            float t=ray.direction.y<0.?brickEnd:brick.distance;
            float guard=2.e-6*(abs(ray.origin.y)+abs(t*ray.direction.y));
            lowY=(fma(ray.direction.y,t,ray.origin.y)-guard)/size-float(brick.cell.y*brickSide)-.0002;
        }
        if (directoryValue != vacantBrick && brickEnd > brick.distance &&
            (roof==0u||lowY<=float(roof)/255.)) {
            bool compact=(directoryValue&compactBrickFlag)!=0u;
            uint header=directoryValue&~compactBrickFlag;
            uint offset=compact?bricks.entries[header]:directoryValue;
            uint details=!compact&&view.sectionState.y!=0u?bricks.entries[view.sectionState.y+directoryEntry]:vacantBrick;
            uint patches=details==vacantBrick?vacantBrick:bricks.entries[details];
            ivec3 first = brick.cell*brickSide;
            Ray brickRay = Ray(ray.origin-vec3(first)*size,ray.direction);
            ivec3 available = min(ivec3(brickSide),dimensions-first);
            Traversal walk = startTraversal(brickRay,size,available,brick.distance,brick.entryNormal);
            uint slices=roof==0u?bounds:0xffffffu;
            for (int c = 0; c < 3*brickSide && inside(walk.cell,available) && walk.distance < brickEnd; ++c) {
                float next = nextBoundary(walk);
                uint cell=nativeVoxelCellOffset(walk.cell);
                uint axes=(1u<<walk.cell.x)|(256u<<walk.cell.y)|(65536u<<walk.cell.z);
                uint quadrant=uint((walk.cell.x>>2)+2*(walk.cell.z>>2));
                bool above=roof!=0u&&lowY>float((bounds>>(6u*quadrant))&63u)/63.;
                uint address=above||(slices&axes)!=axes?vacantBrick:
                    (compact?nativeVoxelCompactCellAddress(header,offset,cell):offset+cell);
                if(address!=vacantBrick) {
                    SolidCell material=nativeReadSolidCell(address);
                    uint flags=material.surface>>24u;
                    SolidPatch footprint=SolidPatch(uvec2(0),0u,0u,0u,0u);
                    if((flags&contour)!=0u&&(compact||patches!=vacantBrick))
                        footprint=nativeVoxelPatch(compact?address+1u:patches+cell);
                    float cellEnd=min(next,brickEnd);
                    bool opaque=nativeVoxelTraceLayer(instance,address,material,footprint,brickRay,walk,
                        cellEnd,size,accept,attributes,solid,glass);
                    if(anyHit&&opaque)return;
                    uint layers=footprint.projectionAndCount>>2u;
                    for(uint layer=0u;layer<layers;++layer) {
                        uint relative=footprint.firstLayer+2u*layer;
                        uint extra=compact?offset+relative:nativeVoxelDisplayAddress(details,relative);
                        bool hit=nativeVoxelTraceLayer(instance,extra,nativeReadSolidCell(extra),
                            nativeVoxelPatch(extra+1u),brickRay,walk,
                            cellEnd,size,accept,attributes,solid,glass);
                        if(anyHit&&hit)return;
                        opaque=opaque||hit;
                    }
                    if(opaque)return;
                }
                if (next >= brickEnd) break;
#ifdef NATIVE_PRIMARY_SPATIAL
                // One horizontal skip path for both metadata encodings:
                // a height bound certifies a 4x4 quadrant, an empty Y
                // slice the complete row. Never cross a Y boundary or tie.
                if(above||(slices&(256u<<walk.cell.y))==0u) {
                    int axis=walk.next.x<walk.next.z?0:2;
                    float stop=min(brickEnd,min(walk.next.y,walk.next[2-axis]));
                    int mask=above?3:7;
                    int local=walk.cell[axis]&mask;
                    int run=walk.step[axis]>0?mask-local:local;
                    while(run>0&&walk.next[axis]+walk.delta[axis]<stop) {
                        walk.cell[axis]+=walk.step[axis];
                        walk.next[axis]+=walk.delta[axis];
                        --run;
                    }
                    next=nextBoundary(walk);
                }
#endif
                advance(walk,next);
            }
        }
        if (boundary >= end) break;
        advance(brick,boundary);
    }
}

NativeVoxelQueryHit nativeVoxelTraceInstanceClosest(uint instance, vec3 origin, vec3 direction,
                                                    float minimum, float maximum, uint accept) {
    NativeVoxelQueryHit solid = nativeVoxelMiss(maximum), glass = nativeVoxelMiss(maximum);
    nativeVoxelTraceInstance(instance,Ray(origin,direction),minimum,maximum,accept,false,true,false,solid,glass);
    if (glass.distance<solid.distance) return glass;
    return solid;
}

bool nativeVoxelWorldBoundsIntersect(Ray ray, vec3 inverseDirection, bvec3 parallel, vec3 low, vec3 high,
                                    float originGuard, float minimum, float maximum) {
    low-=vec3(originGuard);
    high+=vec3(originGuard);
    for(int axis=0;axis<3;++axis) {
        if(parallel[axis]) {
            // Ignore an almost-parallel slab rather than rejecting a
            // distant, valid crossing while computing the reciprocal.
            if(ray.direction[axis]==0.0&&(ray.origin[axis]<low[axis]||ray.origin[axis]>high[axis]))
                return false;
            continue;
        }
        vec2 segment=(vec2(low[axis],high[axis])-ray.origin[axis])*inverseDirection[axis];
        minimum=max(minimum,min(segment.x,segment.y));
        maximum=min(maximum,max(segment.x,segment.y));
        if(maximum<minimum)return false;
    }
    return true;
}

void nativeVoxelTraceScene(Ray ray, float minimum, float maximum, uint accept, bool section, bool attributes,
                           bool anyHit,inout NativeVoxelQueryHit solid,inout NativeVoxelQueryHit glass) {
    uint hierarchy=view.sectionState.w;
    if(hierarchy==0u) {
        for(uint instance=0u;instance<view.frame.z;++instance) {
            nativeVoxelTraceInstance(instance,ray,minimum,maximum,accept,section,attributes,anyHit,solid,glass);
            if(anyHit&&solid.instance!=queryInvalidInstance)return;
        }
        return;
    }

    // Internal nodes span contiguous instance indices. Traversing the
    // threaded tree still visits candidates in the original order, so tied
    // materials and the glass/opaque clipping rules are unchanged.
    bvec3 parallel=lessThan(abs(ray.direction),vec3(1.e-20));
    vec3 inverseDirection=1.0/mix(ray.direction,vec3(1),parallel);
    vec3 absoluteOrigin=abs(ray.origin);
    // 32 float epsilons cover the ray origin's world-to-local subtraction.
    float originGuard=3.8146973e-6*max(1.0,max(max(absoluteOrigin.x,absoluteOrigin.y),absoluteOrigin.z));
    uint end=bricks.entries[hierarchy+3u];
    vec3 root=uintBitsToFloat(uvec3(bricks.entries[hierarchy],bricks.entries[hierarchy+1u],bricks.entries[hierarchy+2u]));
    vec3 quantum=uintBitsToFloat(uvec3(bricks.entries[hierarchy+4u],bricks.entries[hierarchy+5u],bricks.entries[hierarchy+6u]));
    // Conservative even with a large translated origin, rounded quantum
    // and separate multiply/add on devices without fused arithmetic.
    vec3 guard=4.768372e-7*(abs(root)+65536.*quantum);
#ifdef NATIVE_PRIMARY_SPATIAL
    // Transform the ray once. Test the quantized slabs directly in t-space.
    // Pad for cancellation when root and eye are far from the local origin.
    vec3 slabScale=quantum*inverseDirection;
    vec3 bias=(root-ray.origin)*inverseDirection;
    vec3 pad=(2.*guard+originGuard)*abs(inverseDirection);
    vec3 enterBase=bias-pad,exitBase=bias+pad;
    bvec3 reverse=lessThan(inverseDirection,vec3(0));
    bool axial=any(parallel);
#endif
    hierarchy+=8u;
    uint node=0u;
#ifdef NATIVE_RAY_PACKET
    // Primary rays have the same root. Walk a single threaded frontier per
    // active subgroup. Individual misses sleep until their escape address.
    uint resume=0u;
#endif
    while(node<end) {
        uint offset=hierarchy+4u*node;
        uvec3 bounds=uvec3(bricks.entries[offset],bricks.entries[offset+1u],bricks.entries[offset+2u]);
        vec3 q0=vec3(bounds&65535u),q1=vec3(bounds>>16u);
        uint link=bricks.entries[offset+3u];
        bool leaf=(link&0x80000000u)==0u;
        uint escape=leaf?node+1u:(link&0x7fffffffu);
        float limit=min(maximum,(accept&queryOpaque)!=0u?solid.distance:glass.distance);
#ifdef NATIVE_PRIMARY_SPATIAL
        vec3 t0=fma(mix(q0,q1,reverse),slabScale,enterBase);
        vec3 t1=fma(mix(q1,q0,reverse),slabScale,exitBase);
        if(axial) {
            // Exactly parallel axes reject only origins outside the slab.
            // Nearly parallel axes retain the reference conservative test.
            bvec3 outside=greaterThan(max(t0,-t1),vec3(0));
            vec3 reject=mix(vec3(-rayInfinity),vec3(rayInfinity),outside);
            t0=mix(t0,mix(vec3(-rayInfinity),reject,equal(ray.direction,vec3(0))),parallel);
            t1=mix(t1,vec3(rayInfinity),parallel);
        }
        bool intersects=max(max(t0.x,t0.y),max(t0.z,minimum))<=min(min(t1.x,t1.y),min(t1.z,limit));
#else
        vec3 low=root+q0*quantum-guard,high=root+q1*quantum+guard;
        bool intersects=nativeVoxelWorldBoundsIntersect(ray,inverseDirection,parallel,low,high,originGuard,minimum,limit);
#endif
#ifdef NATIVE_RAY_PACKET
        bool activeRay=node>=resume;
        bool hitNode=activeRay&&intersects;
        if(activeRay&&!hitNode)resume=escape;
        if(!subgroupAny(hitNode)) {
            node=escape;
            continue;
        }
        if(hitNode&&leaf) {
#else
        if(!intersects) {
            node=escape;
            continue;
        }
        if(leaf) {
#endif
            nativeVoxelTraceInstance(link,ray,minimum,maximum,accept,section,attributes,anyHit,solid,glass);
            if(anyHit&&solid.instance!=queryInvalidInstance)return;
        }
        ++node;
    }
}

NativeVoxelQueryHit nativeVoxelTraceClosest(vec3 origin, vec3 direction,
                                            float minimum, float maximum, uint accept) {
    NativeVoxelQueryHit solid=nativeVoxelMiss(maximum),glass=nativeVoxelMiss(maximum);
    nativeVoxelTraceScene(Ray(origin,direction),minimum,maximum,accept,false,true,false,solid,glass);
    if(glass.distance<solid.distance)return glass;
    return solid;
}

bool nativeVoxelTraceOccluded(vec3 origin, vec3 direction, float minimum, float maximum) {
    NativeVoxelQueryHit solid=nativeVoxelMiss(maximum),glass=nativeVoxelMiss(maximum);
    nativeVoxelTraceScene(Ray(origin,direction),minimum,maximum,queryOpaque,false,false,true,solid,glass);
    return solid.instance!=queryInvalidInstance;
}

#endif
