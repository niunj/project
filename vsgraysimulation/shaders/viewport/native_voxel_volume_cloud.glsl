#ifndef VSGRAYSIM_NATIVE_VOXEL_VOLUME_CLOUD_GLSL
#define VSGRAYSIM_NATIVE_VOXEL_VOLUME_CLOUD_GLSL

#include "native_voxel_cloud_types.glsl"

// The fullscreen pass can index its frame buffer directly. The alternate
// signatures take a caller-owned array for stand-alone shader use.
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
#define NATIVE_CLOUD_ARRAY_PARAMETER
#define NATIVE_CLOUD_ARRAY_ARGUMENT
#define NATIVE_CLOUD_OBJECT(index) NATIVE_CLOUD_GLOBAL_BUFFER[index]

// Both lights enter the cloud before the local optical path is integrated.
// Surfaces continue to receive the full-column terrestrial moonlight.
void nativeCloudIlluminant(out vec3 worldDirection,out vec3 radiance)
{
    radiance=voxelFrame.cloudSun.rgb;
    worldDirection=voxelFrame.sunDirection.xyz;
    if(max(max(radiance.r,radiance.g),radiance.b)<1.e-6) {
        radiance=voxelFrame.moonRadiance.rgb*voxelFrame.moonDirection.w;
        worldDirection=voxelFrame.moonDirection.xyz;
    }
}
#else
#define NATIVE_CLOUD_ARRAY_PARAMETER in NativeCloudObject objects[NATIVE_CLOUD_CAPACITY],
#define NATIVE_CLOUD_ARRAY_ARGUMENT objects,
#define NATIVE_CLOUD_OBJECT(index) objects[index]
#endif

bool nativeCloudIlluminates(vec3 incident)
{
    return max(max(incident.r,incident.g),incident.b)>1.e-10;
}

const vec3 nativeCloudShapeMin = vec3(-1.58, -.82, -1.39);
const vec3 nativeCloudShapeMax = vec3(1.90, 1.90, 1.39);
const mat3 nativeCloudDetailBasis = mat3(vec3(.8, .6, 0.0),
    vec3(-.36, .48, .8), vec3(.48, -.64, .6));

// The first 2048 x 1024 texels cache the original value-noise corners. Each
// texel stores two consecutive Z planes; hardware filters XY, then we mix Z.
// Coordinates outside this finite chart still use the original unbounded hash.
const int nativeCloudNoiseSize=128;
const int nativeCloudNoiseColumns=16;
const int nativeCloudNoiseRows=nativeCloudNoiseSize*nativeCloudNoiseSize/nativeCloudNoiseColumns;
const int nativeCloudTransportSize=40;
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
ivec3 nativeCloudTransportGrid(int slot) {
    return (voxelFrame.cloudLightBlockers[slot]&0x10000u)!=0u?ivec3(20,40,20):ivec3(40);
}
#endif
// Two banks in columns 1800..2039 of each occupied transport slot.
// Bank 1 stores diffuse energy, bank 0 its directional moment. The last
// eight columns hold a second spatial scale with eight vertical levels.
const ivec3 cloudBankSize=ivec3(8,8,5);
ivec2 cloudBankAddress(ivec3 p,int slot) {
    return ivec2(2040+p.x,nativeCloudNoiseRows+nativeCloudTransportSize*slot+5*p.y+p.z);
}
const ivec3 diffusionSize=ivec3(15,16,20);
ivec2 diffusionAddress(ivec3 p,int slot,int bank) {
    return ivec2(1800+120*bank+15*(p.y&7)+p.x,
                 nativeCloudNoiseRows+nativeCloudTransportSize*slot+20*(p.y>>3)+p.z);
}
int nativeCloudMaskColumn(ivec2 cell) {
    const int n=nativeCloudTransportSize;
    return n*n+cell.y*(n/8)+(cell.x>>3);
}
#ifdef NATIVE_CLOUD_READ_TRANSPORT
#ifdef NATIVE_CLOUD_QUEUE_TRACE
layout(set=0,binding=4) uniform sampler2D cloudTransportField;
#else
layout(set=2,binding=0) uniform sampler2D cloudTransportField;
#endif
#endif

vec4 nativeCloudNoiseHash(uvec4 hash)
{
    hash = (hash ^ (hash >> 16)) * 2246822519u;
    return vec4(hash ^ (hash >> 13)) * (1.0 / 4294967296.0);
}

float nativeCloudNoise(vec3 point)
{
    uvec3 base = uvec3(ivec3(floor(point)));
    uvec3 next = base + 1u;
    vec3 fraction = fract(point);
    vec3 weight = fraction * fraction * (3.0 - 2.0 * fraction);
#ifdef NATIVE_CLOUD_READ_TRANSPORT
    ivec3 cell=ivec3(floor(point))+ivec3(48);
    if(voxelFrame.cloudHistorySampling.w>0u && all(greaterThanEqual(cell,ivec3(0))) &&
       all(lessThan(cell,ivec3(nativeCloudNoiseSize-1)))) {
        ivec2 tile=ivec2(cell.z%nativeCloudNoiseColumns,cell.z/nativeCloudNoiseColumns);
        vec2 uv=(vec2(tile*nativeCloudNoiseSize+cell.xy)+.5+weight.xy)/
            vec2(textureSize(cloudTransportField,0));
        vec2 corners=textureLod(cloudTransportField,uv,0).rg;
        return mix(corners.x,corners.y,weight.z);
    }
#endif
    uvec4 xy = uvec4(base.x, next.x, base.x, next.x) * 1597334677u ^
               uvec4(base.y, base.y, next.y, next.y) * 3812015801u;
    vec4 lower = nativeCloudNoiseHash(xy ^ (base.z * 2798796415u));
    vec4 upper = nativeCloudNoiseHash(xy ^ (next.z * 2798796415u));
    vec4 layer = mix(lower, upper, weight.z);
    vec2 row = mix(layer.xz, layer.yw, weight.x);
    return mix(row.x, row.y, weight.y);
}

float nativeCloudDetail(vec3 point, float footprint, float period, vec3 seed)
{
    float weight = 1.0 - smoothstep(.20, .65, footprint / period);
    if (weight <= 0.0)
        return 0.0;
    return (nativeCloudNoise(nativeCloudDetailBasis * (point / period) + seed) - .5) * weight;
}

vec2 nativeCloudHeading(NativeCloudObject cloud)
{
    vec2 heading = cloud.shape.xy;
    float squareLength = dot(heading, heading);
    return squareLength > .001 ? heading * inversesqrt(squareLength) : vec2(1.0, 0.0);
}

vec3 nativeCloudShapePoint(vec3 offset, vec3 radii, vec2 heading)
{
    float height = offset.y / radii.y;
    return vec3(dot(heading, offset.xz) / radii.x + .20 * height,
                height, dot(vec2(-heading.y, heading.x), offset.xz) / radii.z);
}

// Projecting the lobe centre onto a box gives the maximum quartic lobe
// over that box. A zero half-extent is the ordinary point evaluation.
float nativeCloudLobe(vec3 local,vec3 halfExtent,vec3 center,vec3 radii)
{
    vec3 point=max(abs(local-center)-halfExtent,vec3(0))/radii;
    float radial=max(0.0,1.0-dot(point,point));
    return radial*radial;
}

float nativeCloudIceWeight(NativeCloudObject cloud)
{
    // Regional cloud records store altitude above the sea-level weather
    // chart. An overcast sheet or a deep anvil uses the existing kernels.
    if (cloud.windTime.y >= .24 || cloud.centerExtinction.y <= 5100.0) return 0.0;
    float aspect=max(cloud.radiiSeed.x,cloud.radiiSeed.z)/max(1.0,cloud.radiiSeed.y);
    return smoothstep(5100.0,5550.0,cloud.centerExtinction.y)*smoothstep(7.0,11.0,aspect)*
        (1.0-smoothstep(.05,.24,cloud.windTime.y));
}

float nativeCloudIceStream(vec3 point, vec2 seed, float footprint)
{
    vec2 ribbon=point.xz*vec2(.85,1.0);
    float rim=1.0-smoothstep(.44,1.31,dot(ribbon,ribbon));
    if(rim<=0.0||point.y<=-.82||point.y>=.96)return 0.0;
    // A stretched curl bends a few coherent fibres. Keep an optical mean
    // when their projected widths are too small, including in shadow rays.
    float curl=nativeCloudNoise(vec3(3.2*point.x+17.0*seed.x,3.6*point.z+11.0*seed.y,2.0))-.5;
    float arc=point.x*(1.0-.72*point.x*point.x)*(seed.y<.5?-.19:.19);
    // Ice crystals below the parent ribbon drift across it. Shear the
    // fibres through the volume so an oblique view reveals hooks and gaps.
    float fall=smoothstep(.12,.86,-point.y+.21*curl);
    float transverse=point.z+arc+.42*curl+fall*(.20+.23*seed.y);
    float centre=.24*curl+.16*sin(3.4*point.x+5.1*point.z+9.0*seed.x)-.12*point.x;
    float height=point.y-centre;
    float core=1.0-smoothstep(.055,.40,abs(height));
    float skirt=smoothstep(-.81,-.47,height)*(1.0-smoothstep(-.31,.08,height));
    if(core+skirt<=0.0)return 0.0;
    float width=1.0-smoothstep(15.0,105.0,footprint);
    float strands=.38;
    if(width>0.0) {
        vec3 streak=vec3(2.8*point.x+1.3*curl+31.0*seed.y,
            14.0*transverse+17.0*seed.x,1.5*height+5.0);
        strands=mix(strands,smoothstep(.28,.72,nativeCloudNoise(streak)),width);
    }
    float breaks=smoothstep(-.25,.19,curl);
    return rim*mix(.12,1.0,breaks)*(core*(.06+.82*strands)+.36*skirt*strands*strands);
}

vec3 nativeCloudWeatherProfile()
{
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    vec2 rate = max(vec2(0.0), voxelFrame.precipitation.xy);
    vec2 precipitation = rate / (rate + vec2(8.0, 1.35));
    precipitation.y *= 1.0 - precipitation.x;
    float overcast = voxelFrame.precipitation.w;
    float broken = smoothstep(.24, .45, overcast) * (1.0 - smoothstep(.48, .91, overcast));
    return vec3(precipitation, .53 * broken * (1.0 - max(precipitation.x, precipitation.y)));
#else
    return vec3(0.0);
#endif
}

// The three neighbouring updrafts in a triangular cell define rounded,
// overlapping crowns. Even after jitter, each cap has support below the
// triangle altitude, so it dies out before its vertex leaves the stencil.
float nativeCloudSheetCap(vec2 point, ivec2 vertex)
{
    uvec2 xy = uvec2(vertex);
    uint hash = (xy.x * 1597334677u) ^ (xy.y * 3812015801u);
    hash = (hash ^ (hash >> 16u)) * 2246822519u;
    hash ^= hash >> 13u;
    vec3 random = vec3(uvec3(hash, hash >> 10u, hash >> 20u) & 1023u) / 1023.0;
    vec2 centre = vec2(float(vertex.x) + .5 * float(vertex.y), .8660254 * float(vertex.y));
    vec2 delta = point - centre - .13 * (random.xy - .5);
    float radius = .64 + .12 * random.z;
    float radial = max(0.0, 1.0 - dot(delta, delta) / (radius * radius));
    return (.62 + .38 * random.x) * radial * inversesqrt(max(.19, radial));
}

float nativeCloudSheetCrown(vec2 point)
{
    float row = point.y / .8660254;
    vec2 skew = vec2(point.x - .5 * row, row);
    ivec2 vertex = ivec2(floor(skew));
    vec2 rest = fract(skew);
    bool lower = rest.x + rest.y < 1.0;
    float a = nativeCloudSheetCap(point, vertex + ivec2(1, 0));
    float b = nativeCloudSheetCap(point, vertex + ivec2(0, 1));
    float c = nativeCloudSheetCap(point, lower ? vertex : vertex + ivec2(1));
    // Smooth the contact between two lobes without lifting an empty gap.
    float shoulder = max(a,b) + .12 * min(a,b);
    return max(shoulder,c) + .12 * min(shoulder,c);
}

#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
// Rounded entrainment lobes at the corners of a warped three-dimensional
// cell. Each radius plus its centre jitter is below one cell. A corner
// leaves the stencil only after its contribution has reached zero.
// 127 intervals + a repeated boundary sample per axis. The analytic
// path and the packed texture share a 16-cell period in cloud space.
const float nativeThermalScale=16./float(nativeCloudNoiseSize-1);
float nativeThermalAnalytic(vec3 domain) {
    uvec3 cell=uvec3(ivec3(floor(domain)));
    vec3 rel=fract(domain);
    float crown=0.;
    for(int i=0;i<8;++i) {
        uvec3 k=uvec3(i&1,(i>>1)&1,(i>>2)&1);
        uvec3 id=(cell+k)&uvec3(15u);
        uint key=(id.x*1597334677u)^(id.y*3812015801u)^(id.z*2798796415u);
        vec4 jitter=nativeCloudNoiseHash(uvec4(key)^uvec4(0u,79463u,295075u,47971u));
        vec3 v=rel-vec3(k)-.32*(jitter.xyz-.5);
        float radius=.56+.25*jitter.w;
        float lobe=max(0.,1.-dot(v,v)/(radius*radius));
        crown=max(crown,lobe)+.15*min(crown,lobe);
    }
    return min(1.,crown);
}

float nativeThermalCluster(vec3 domain) {
#ifdef NATIVE_CLOUD_READ_TRANSPORT
    if(voxelFrame.cloudHistorySampling.w>0u) {
        vec3 p=fract(domain/16.)*float(nativeCloudNoiseSize-1);
        int z=int(p.z);
        ivec2 tile=ivec2(z%nativeCloudNoiseColumns,z/nativeCloudNoiseColumns);
        vec2 uv=(vec2(tile*nativeCloudNoiseSize)+.5+p.xy)/vec2(textureSize(cloudTransportField,0));
        vec2 ba=textureLod(cloudTransportField,uv,0).ba;
        return mix(ba.x,ba.y,fract(p.z));
    }
#endif
    return nativeThermalAnalytic(domain);
}

float nativeCumulusSpacing(vec3 radii)
{
    return clamp(.94*sqrt(radii.y*min(radii.x,radii.z)),210.0,820.0);
}

#endif

// Weather coordinates are shared by all overlapping objects. Integrated
// wind travel, rather than object lifetime, carries the parent eddies
// across parcel boundaries. Distances and filtering are in metres.
vec3 nativeWeatherChart(vec3 point) {
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    vec2 travel=voxelFrame.precipitationTravel.xy;
    point.xz-=vec2(dot(travel,voxelFrame.cloudEast.xz),dot(travel,voxelFrame.cloudNorth.xz));
    point.xz+=voxelFrame.regionalDeck.w*vec2(413.,-267.);
    point.x-=.23*point.y*voxelFrame.cloudPhysics.y;
#endif
    return point;
}

// A regional cloud has a synoptic chart even at low cover. Coverage
// changes the envelope, never the sampling origin of an existing bank.
// Explicit standalone objects have no chart and keep their authored seed.
bool nativeWeatherRegion() {
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    return voxelFrame.regionalDeck.z>0.;
#else
    return false;
#endif
}

float nativeCloudSheet(vec3 local, vec3 radii, vec2 seed, float footprint, vec3 regime,vec3 weather)
{
    // Horizontally overlapping volumes have a rolling, nearly level base
    // with a softer top. Both levels are reshaped by the same large cells.
    float rim = 1.0 - smoothstep(.28, 1.37, dot(local.xz, local.xz));
    if (rim <= 0.0 || local.y <= -.82 || local.y >= 1.14) return 0.0;
    bool regional=nativeWeatherRegion();
    vec3 parcel=vec3(local.xz*3.1+19.*seed,4.6);
    vec3 front=weather*vec3(.00049,.00083,.00078);
    float cells=nativeCloudNoise(regional?front.xzy:parcel);
    float detailWeight = 1.0 - smoothstep(160.0, 450.0, footprint);
    float structure = 0.0;
    if (detailWeight > 0.0) {
        vec3 billow = vec3(local.xz * 13.0 + vec2(23.0, 7.0) * seed, 1.6 * local.y + 4.0 * cells);
        vec3 eddy=nativeCloudDetailBasis*(weather*vec3(.0019,.0024,.0028));
        eddy.xz+=vec2(.63,-.41)*cells;
        float rollNoise=nativeCloudNoise(regional?eddy:billow);
        structure=(rollNoise-.5)*detailWeight;
    }
    float rain = regime.x;
    float snow = regime.y;
    float scud = cells * cells;
    float base = -.74 + .19 * cells + .13 * structure;
    float top = .31 + .44 * cells + .245 * structure;
    float developed = smoothstep(130.0, 355.0, radii.y) * (1.0 - .30 * rain - .48 * snow);
    // Below even the lowest eroded crown, its top fade is identically one.
    // Skip the cap and tuft work there for primary and lighting rays alike.
    float minimumTop = mix(top, min(-.18, -.295 + .25 * cells + .22 * structure), developed);
    if (developed > 0.0 && local.y > max(-.42,minimumTop)) {
        // Size convection cells in metres. The weather object's horizontal
        // radius spans kilometres and is not a suitable billow length.
        // Undo the shape shear so a vertical ray crosses a coherent crown.
        vec2 metres = vec2(local.x - .20 * local.y, local.z) * radii.xz;
        float spacing = clamp(1.55 * radii.y, 340.0, 1180.0);
        vec2 domain = metres / spacing + 39.0 * seed +
            vec2(.84 * cells + .73 * structure, -.56 * cells + .63 * structure);
        if(regional)domain=weather.xz/770.+vec2(.93*cells+.58*structure,.65*structure-.74*cells);
        float capWeight = 1.0 - smoothstep(.28 * spacing, .72 * spacing, footprint);
        float cap = .48;
        if (capWeight > 0.0) cap = mix(cap, nativeCloudSheetCrown(domain), capWeight);
        float relief = -.18 + .25 * cells + .22 * structure + .89 * cap;
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
        // A common updraft envelope joins neighbouring stratocumulus heads.
        // Preserve the lower bound used by the early-out above.
        float roll=nativeCloudNoise(vec3(metres/(2.75*spacing)+12.*seed,2.3));
        vec4 state=voxelFrame.cloudPhysics;
        float energy=state.x*(.35+.65*state.z)*(1.-.67*state.w);
        // Organise broad rolls into moist streets. Keep the cloud base,
        // the support used by empty-space traversal and the footprint fade.
        float ridge=2.*roll-1.;
        float formation=smoothstep(.14,.79,cap+.28*ridge);
        relief+=capWeight*smoothstep(.05,.48,cap)*(.58*roll-.24+
            energy*(.39*formation-.16+.21*ridge));
#endif
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
        // Developed stratocumulus also needs a secondary scale. Warp it
        // with the parent updraft so the ridges follow the same advection.
        float secondary=1.-smoothstep(.045,.15,footprint/spacing);
        if(secondary>.001) {
            vec2 turn=vec2(.77*cap,.58*cells)+energy*vec2(ridge-.62*structure,.48*cap);
            float bud=nativeCloudSheetCrown(3.84*domain+turn);
            relief+=(.29+.28*energy)*secondary*(bud-.49)*smoothstep(.08,.47,cap);
            // Open saddles, not circular holes through the entire deck.
            relief-=energy*secondary*.24*(1.-formation)*(1.-bud);
            relief=max(relief,-.295+.25*cells+.22*structure);
        }
#endif
        // Local entrainment breaks the shoulder into tufts. Keep the
        // underside and interior free of this extra optical-density sample.
        // Rising crowns retain small condensate tufts even on a much wider
        // cloud. Bound their physical scale independently of the updraft.
        float tuftPeriod = clamp(.22 * spacing, 70.0, 128.0);
        float tuftWeight = (1.0 - smoothstep(.22 * tuftPeriod, .70 * tuftPeriod, footprint)) *
            smoothstep(relief - .25, relief, local.y);
        if (tuftWeight > 0.0)
            relief += .23 * tuftWeight * (nativeCloudNoise(vec3(metres / tuftPeriod +
                vec2(cells + 17.0 * seed.x, structure + 11.0 * seed.y), 3.0 + 1.2 * local.y)) - .5);
        // The developed core rolls down toward neighbouring sheets rather
        // than raising a whole kilometre-wide object to the same height.
        vec2 coreOffset = metres / radii.xz - .48 * (seed - .5);
        float skirt = smoothstep(.06, .93, dot(coreOffset,coreOffset) + .18 * (cells-.5));
        float raised = smoothstep(385.0, 590.0, radii.y) * smoothstep(.62,.93,seed.x) *
            (1.0 - max(rain,snow));
        relief -= raised * skirt * max(0.0, .78 * (relief + .18));
        top = mix(top, min(relief, 1.05), developed);
    }
    // Rain collects into the darker cores of a deep sheet. In snow, a
    // wider condensation transition connects to a finer elevated ice veil.
    float wetBase = max(-.815, base - rain * (.045 + .105 * scud));
    float baseFade = .31 - .11 * rain + .17 * snow;
    float topFade = min(.25 + .11 * snow, 1.13 - top);
    float vertical = smoothstep(wetBase, wetBase + baseFade, local.y) *
                     (1.0 - smoothstep(top, top + topFade, local.y));
    float boundary = vertical * (1.0 - vertical);
    float closeWeight = 1.0 - smoothstep(12.0, 38.0, footprint);
    if (boundary > .01 && closeWeight > 0.0) {
        // Small wisps break up the condensation transition, while the
        // optically thick body keeps its lower-frequency sheet structure.
        vec3 wisp = vec3(local.xz * 62.0 + vec2(17.0, 33.0) * seed, 5.0 * local.y + 2.0 * cells);
        float crown = smoothstep(.06, .59, local.y);
        vertical += mix(1.25, 1.80, crown) * closeWeight * boundary * (nativeCloudNoise(wisp) - .5);
    }
    // Snow retains a thin gap in extinction below the upper veil. Use the
    // same filtered sheet for primary, sky, and shadow queries.
    float dryGap = max(0.0, 1.0 - 4.0 * abs(local.y - (.11 + .22 * cells + .13 * structure)));
    vertical *= 1.0 - .34 * snow * dryGap;
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Cut into the shell in all three dimensions. Attenuate inside a solid
    // rain deck to avoid punching pinholes through an overcast ceiling.
    float skin=boundary*closeWeight*developed;
    if(skin>.001) {
        vec2 xz=vec2(local.x-.20*local.y,local.z)*radii.xz;
        vec3 chart=vec3(xz.x,local.y*radii.y,xz.y)/clamp(.32*radii.y,86.,196.);
        vec3 hollow=nativeCloudDetailBasis*chart+vec3(14.*seed,3.)+
                    vec3(structure,.64*cells,-structure);
        float tuft=smoothstep(.22,.80,nativeCloudNoise(hollow));
        vertical=clamp(vertical+skin*1.62*(tuft-.48),0.,1.);
    }
#endif
    float cover = mix(1.0, clamp(2.17 * (cells + .19 * structure - .18), 0.0, 1.0), regime.z);
    return rim * cover * vertical * (.68 + .59 * cells + .27 * structure + .20 * rain * scud);
}

vec2 nativeCloudLobes(vec3 local,vec3 halfExtent,vec3 radii,vec2 seeds,float stratiform,float fairShallows)
{
    vec2 shapeSeed = fract(vec2(dot(seeds, vec2(7.13, 3.71)), dot(seeds, vec2(11.71, 5.19))));
    // The noise coordinates above clamp the aspect for anti-aliasing. Use
    // the actual envelope for morphology so an updraft can raise the crown
    // even when the horizontal dimensions reach that noise clamp.
    float verticalAspect=radii.y*inversesqrt(max(1.0,radii.x*radii.z));
    float developed=smoothstep(.095,.28,verticalAspect)*(1.0-smoothstep(.22,.70,stratiform));
    float bodyWidth = .94 - .14 * developed + .09 * fairShallows;
    float body = nativeCloudLobe(local,halfExtent, vec3(0.0), vec3(bodyWidth, .86, bodyWidth));
    float crown = nativeCloudLobe(local,halfExtent,
        vec3(-.43 + .49 * seeds.x - .12 * developed, .37 + .22 * seeds.y + .34 * developed, -.22 + .44 * shapeSeed.x),
        vec3(.46 + .20 * shapeSeed.y + .05 * developed, .53 + .13 * seeds.x + .14 * developed, .43 + .23 * seeds.y));
    float crest = nativeCloudLobe(local,halfExtent,
        vec3(.32 + .23 * shapeSeed.y - .18 * developed, .58 + .13 * seeds.x + .31 * developed, -.36 + .40 * seeds.y),
        vec3(.35 + .14 * shapeSeed.x + .05 * developed, .46 + .15 * seeds.y + .09 * developed, .36 + .17 * shapeSeed.y));
    float flank = nativeCloudLobe(local,halfExtent,
        vec3(-.56 + .99 * shapeSeed.x, -.03 + .26 * shapeSeed.y, .44 - .85 * seeds.y),
        vec3(.49 + .16 * seeds.x, .42 + .13 * shapeSeed.y, .48 + .15 * shapeSeed.x));
    float turret = nativeCloudLobe(local,halfExtent,
        vec3(-.44 + .82 * shapeSeed.y, .82 + .09 * seeds.y + .34 * developed, .40 - .82 * seeds.x),
        vec3(.28 + .12 * seeds.y + .05 * developed, .28 + .10 * seeds.x, .30 + .11 * shapeSeed.x));
    float lip = nativeCloudLobe(local,halfExtent, vec3(.70 - .20 * seeds.y, .10 + .30 * seeds.x, .25 - .60 * shapeSeed.y),
        vec3(.34, .32 + .10 * seeds.y, .36));
    float tail = nativeCloudLobe(local,halfExtent, vec3(.77, -.15, -.26), vec3(.69, .31, .34));
    float lobe = max(max(body, (.89 + .21 * developed) * crown),
        max((.82 + .20 * developed - .14 * fairShallows) * crest, (.80 + .10 * fairShallows) * flank));
    lobe = max(lobe, max((.70 + .44 * developed - .34 * fairShallows) * turret, .67 * lip));
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Branching updrafts share the exact same analytic envelope in the
    // occupancy test, light transport, primary rays and sea reflection.
    float convection=developed*voxelFrame.cloudPhysics.x*smoothstep(320.,980.,radii.y)*
                     smoothstep(2400.,5200.,voxelFrame.precipitationWind.w-voxelFrame.precipitationWind.z);
    if(convection>.001) {
        vec3 stem=vec3(-.17+.29*seeds.x,.60,.29-.55*seeds.y);
        float column=nativeCloudLobe(local,halfExtent,stem,vec3(.55,.97,.54));
        float bud=nativeCloudLobe(local,halfExtent,stem+vec3(.24,.72,-.08),vec3(.41,.48,.39));
        float side=nativeCloudLobe(local,halfExtent,stem+vec3(-.44,.42,.18),vec3(.39,.51,.37));
        // Flatten the downwind anvil only on deep, wet towers.
        float anvil=smoothstep(640.,1650.,radii.y)*voxelFrame.cloudPhysics.z;
        float cap=nativeCloudLobe(local,halfExtent,vec3(-.28,1.36,stem.z),
                     vec3(.75+.43*voxelFrame.cloudPhysics.y,.23,.65));
        lobe=max(lobe,convection*max(max(.84*column,bud),max(.92*side,.56*anvil*cap)));
    }
#endif
    return vec2(lobe,tail);
}

bool nativeCloudMayContainDensity(NativeCloudObject cloud,vec3 lower,vec3 upper)
{
    vec3 minimumAbsolute=max(max(lower,-upper),vec3(0));
    float stratiform=clamp(cloud.windTime.y,0.0,1.0);
    if(stratiform>0.0 && dot(minimumAbsolute.xz,minimumAbsolute.xz)<=1.371 &&
       upper.y>=-.821 && lower.y<=1.141) return true;
    if(stratiform>=1.0) return false;
    vec2 ribbon=minimumAbsolute.xz*vec2(.85,1);
    if(nativeCloudIceWeight(cloud)>0.0 && dot(ribbon,ribbon)<=1.311 &&
       upper.y>=-.821 && lower.y<=.961) return true;
    // Bound both filtered noise octaves independently of ray footprint,
    // wind age and camera-dependent crown relief. Optical depth in an
    // excluded cell is exactly zero even for the finest windblown thread.
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Envelope of the thermal displacement before independent noise warping.
    float cap=(1.-stratiform)*smoothstep(-.65,.24,upper.y);
    vec3 margin=cap*vec3(.09,.29+.18*voxelFrame.cloudPhysics.x,.105);
    lower-=margin;
    upper+=margin;
    upper.x+=cap*.16*voxelFrame.cloudPhysics.y;
#endif
    vec3 warpedMin=min(.775*lower,1.225*lower)-vec3(.0001,.2951,.0001);
    vec3 warpedMax=max(.775*upper,1.225*upper)+vec3(.0001,.2951,.0001);
    vec3 radii=max(vec3(1),cloud.radiiSeed.xyz);
    // fairShallows only changes the body's radius and the positive weights
    // of the other lobes. Its upper limit conservatively encloses all.
    vec2 lobes=nativeCloudLobes(.5*(warpedMin+warpedMax),.5*(warpedMax-warpedMin),
        radii,clamp(cloud.shape.zw,vec2(0),vec2(1)),stratiform,1.0);
    return max(lobes.x,lobes.y)>0.0;
}

float nativeCloudDensity(NativeCloudObject cloud,vec3 point,float footprint,float relief,vec3 regime,
                         out float localCondensate)
{
    localCondensate=0.0;
    vec3 offset = point - cloud.centerExtinction.xyz;
    vec3 radii = max(cloud.radiiSeed.xyz, vec3(1.0));
    vec2 heading = nativeCloudHeading(cloud);
    vec3 local = nativeCloudShapePoint(offset, radii, heading);
    vec2 seeds = clamp(cloud.shape.zw, vec2(0.0), vec2(1.0));
    float stratiform = clamp(cloud.windTime.y, 0.0, 1.0);
    vec3 weather=nativeWeatherChart(point);
    if (stratiform >= 1.0) return cloud.centerExtinction.w * nativeCloudSheet(local, radii, seeds, footprint, regime,weather);
    float ice=nativeCloudIceWeight(cloud);
    float iceDensity=ice>0.0?nativeCloudIceStream(local,seeds,footprint):0.0;
    if (ice>=1.0) return cloud.centerExtinction.w*iceDensity;
    float shallow = 1.0-smoothstep(.13,.32,radii.y/max(1.0,min(radii.x,radii.z)));
    float fairShallows = shallow * (1.0 - max(stratiform,max(regime.x,regime.y)));
    float condensation = smoothstep(-.82, mix(-.64,-.72,fairShallows), local.y);
    if (condensation <= 0.0 || any(lessThan(local, nativeCloudShapeMin)) ||
        any(greaterThan(local, nativeCloudShapeMax)) || dot(local, local) > 5.50)
        return cloud.centerExtinction.w*ice*iceDensity;

    float sheet = stratiform > 0.0 ? nativeCloudSheet(local, radii, seeds, footprint, regime,weather) : 0.0;

    // Same normalized body, crown, flank, turrets, lip and lee-side tail
    // as the weather object's CPU density and the previous cloud renderer.
    vec2 aspect = clamp(radii.xz / radii.y, vec2(1.0), vec2(3.2));
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Convective towers travel with their parent. Deform the density only
    // inside its conservative support, never the published liquid bricks.
    vec4 physics=voxelFrame.cloudPhysics;
    float evolve=(1.-stratiform)*(1.-ice)*smoothstep(-.65,.24,local.y);
    float resolve=1.-smoothstep(.16,.58,footprint/max(10.,radii.y));
    vec3 cell=local*vec3(aspect.x,1.,aspect.y);
    bool regional=nativeWeatherRegion();
    vec3 parcel=nativeCloudDetailBasis*(cell*vec3(2.4,.78,2.4))+vec3(7.*seeds.x,3.,11.*seeds.y);
    vec3 ridge=nativeCloudDetailBasis*(weather*vec3(.00115,.00082,.00164));
    float lift=nativeCloudNoise(regional?ridge:parcel)-.5;
    // A broad rising core feeds several smaller, vertically coherent
    // towers. Work in the moving horizontal chart, not screen space. The
    // bounded remap retains the conservative displacement used by the DDA.
    float capFlow=evolve*resolve;
    float tower=smoothstep(145.,480.,radii.y)*(1.-max(regime.x,regime.y));
    if(tower*capFlow>.001) {
        vec2 metres=vec2(local.x-.20*local.y,local.z)*radii.xz;
        float period=clamp(1.86*radii.y,490.,1720.);
        vec2 column=metres/period+17.*seeds+vec2(.24*lift-.12*physics.y*local.y,.19*lift);
        // A rising parcel curls into the downstream shoulder. Drive the
        // cap spacing and dry filaments from the weather and wind shear.
        float buoyancy=physics.x*(.42+.58*physics.z)*(1.-.62*physics.w);
        float roll=smoothstep(.06,1.15,local.y);
        column+=buoyancy*vec2(.36*lift-.53*physics.y*roll,.24*lift*roll);
        vec2 field=weather.xz/vec2(1200.,850.)+vec2(.74*lift,.36*lift+.18*roll);
        if(regional)column=field;
        float plume=nativeCloudSheetCrown(column);
        // Round the upper lobes and separate sinking air between them.
        float head=smoothstep(.12,.87,plume+.38*lift);
        float detach=buoyancy*roll*(1.-smoothstep(.09,.26,footprint/period));
        if(detach>.001) {
            vec2 curl=vec2(-lift,plume-.5)*(.66+.58*roll);
            float daughters=nativeCloudSheetCrown(3.2*column+curl+seeds*7.);
            head+=detach*(.93*(daughters-.46)-.31*(1.-plume));
        }
        lift=mix(lift,clamp(head-.46+.38*lift,-.5,.5),tower*.87);
    }
    local.x+=capFlow*(.16*physics.y+.18*lift);
    local.z+=capFlow*.21*lift;
    local.y-=capFlow*(.24+.36*physics.x+.34*tower)*lift;
#endif
    vec3 detail = local * vec3(aspect.x, 1.0, aspect.y);
    float shortestAxis = min(radii.y, min(radii.x/aspect.x, radii.z/aspect.y));
    vec2 cyclesPerPixel = vec2(3.7, 8.1) * footprint / shortestAxis;
    vec2 resolvedShape = 1.0 - smoothstep(vec2(.31), vec2(.82), cyclesPerPixel);
    float billow = resolvedShape.x>0.0 ? resolvedShape.x*
        (nativeCloudNoise(3.7*detail+vec3(15.0*seeds.x,18.0*seeds.y,9.0))-.5) : 0.0;
    float edge = resolvedShape.y>0.0 ? resolvedShape.y*
        (nativeCloudNoise(8.1*detail+vec3(3.0,24.0*seeds.x,19.0*seeds.y))-.5) : 0.0;
    local *= 1.0 + .35 * billow + .10 * edge;
    local.y += .13 * billow;
    relief *= 1.0 - smoothstep(.15, .72, stratiform);
    float crownBand = relief * smoothstep(.18, .74, local.y) * (1.0 - smoothstep(1.35, 1.74, local.y)) *
        (1.0 - smoothstep(19.0, 64.0, footprint));
    if (crownBand > .002) {
        vec3 updraft = offset * vec3(1.0, .65, 1.0);
        updraft.xz -= .14 * cloud.windTime.xz * cloud.windTime.w;
        // Vertical relief on the crown moves the actual extinction surface.
        // The low-frequency cloud form and its distant shadow stay intact.
        local.y -= .46 * crownBand * nativeCloudDetail(updraft, footprint, 145.0, vec3(18.0 * seeds, 9.0));
    }
    vec2 lobes=nativeCloudLobes(local,vec3(0),radii,seeds,stratiform,fairShallows);
    float lobe=lobes.x,tail=lobes.y;
    if (max(lobe,tail)<=0.0)
        return cloud.centerExtinction.w*mix(sheet*stratiform,iceDensity,ice);
    float edgeBand = smoothstep(.014, .084, lobe) * (1.0 - smoothstep(.46, .87, lobe));
    float fringe = max(smoothstep(.004, .058, lobe), .70 * tail) * (1.0 - smoothstep(.13, .60, lobe));
    float windSpeed = length(cloud.windTime.xz);
    vec2 flow = windSpeed > .001 ? cloud.windTime.xz / windSpeed : heading;
    float along = dot(offset.xz, flow), across = dot(offset.xz, vec2(-flow.y, flow.x));
    float drift = windSpeed * max(cloud.windTime.w, 0.0);
    float shear = clamp(offset.y / radii.y, -1.0, 1.0);
    float scallops = 0.0, pores = 0.0;
    if (edgeBand > .002 && footprint < 66.0) {
        // Large turbulent pockets redistribute the extinction within the
        // shoulder. Smaller pores cut through that shell on a separate axis.
        vec3 turbulent = vec3(along - (.14 + .04 * shear) * drift,
                              offset.y + 22.0 * billow, across + 20.0 * edge);
        scallops = nativeCloudDetail(turbulent, footprint, 102.0, vec3(7.0, 24.0 * seeds));
        pores = nativeCloudDetail(turbulent.zyx, footprint, 35.0, vec3(19.0 * seeds, 5.0));
    }
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // When a whole small lobe spans only a few dozen samples, retain its
    // contiguous skirt and resolve the dilute knots again on approach.
    float fringeFilter=fringe*smoothstep(.016,.065,footprint/min(radii.x,radii.z));
    scallops*=1.0-.55*fringeFilter;
    pores*=1.0-.85*fringeFilter;
#endif
    // Keep resolved hollows and small condensate lobes at the cloud's
    // boundary. Fade into the existing coarse field over the ray footprint.
    float closeWeight = 1.0 - smoothstep(8.0, 32.0, footprint);
    float crownRelief = closeWeight * smoothstep(.20, .76, local.y);
    float erosion = .05 + .09 * (.5 - edge) - edgeBand *
        ((.18 + .18 * closeWeight + .18 * crownRelief) * scallops +
         (.075 + .065 * closeWeight + .085 * crownRelief) * pores);
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Kilometre-scale cumulus viewed from above still resolves individual
    // thermals. Cut saddles and entrainment pockets inside the existing lobe
    // envelope. Primary, shadow and transport rays use the same relief.
    float spacing=nativeCumulusSpacing(radii);
    float resolvedCap=(1.0-stratiform)*(1.0-ice)*
        (1.0-smoothstep(.22*spacing,.68*spacing,footprint));
    if(resolvedCap>.001) {
        vec2 domain=vec2(along,across)/spacing+19.0*seeds+
            vec2(.52*billow-.045*shear*drift/spacing,.35*edge+.21*billow);
        // The same rising eddies feed the near and distant solutions.
        // Preserve object-scale erosion on individual parcels.
        vec2 sharedCap=weather.xz/vec2(490.,380.)+vec2(.83*lift+.31*edge,.66*billow-.49*lift);
        if(regional)domain=sharedCap;
        float cap=nativeCloudSheetCrown(domain);
        float shoulder=smoothstep(-.46,.52,local.y);
        // Smaller turrets grow on the ridges of each updraft; their
        // vertical coherence prevents high-frequency speckled edges.
        float reliefWeight=shoulder*(1.-smoothstep(.06,.21,footprint/spacing));
        if(reliefWeight>.001) {
            float tuft=nativeCloudSheetCrown(2.85*domain+vec2(.45*cap,.65*local.y));
            cap=clamp(cap+reliefWeight*(tuft-.52)*.62,0.,1.);
        }
        // Entrain the optically thick body while retaining a connected
        // skirt. Cutting equally deeply into thin peripheral lobes made
        // small cumuli dissolve into disconnected flecks.
        float body=smoothstep(.065,.42,lobe);
        // Erode the shoulder on two physical scales. Anchor pores in the
        // advected cloud chart, independent of the eye and ray step count.
        vec3 ridge=vec3(along-.074*drift,offset.y*.80,across);
        float detailBand=shoulder*resolvedCap*smoothstep(.035,.21,lobe);
        if(detailBand>.001) {
            float shelf=nativeCloudDetail(ridge,footprint,142.,vec3(14.*seeds,13.));
            float ripple=nativeCloudDetail(ridge.yzx+45.*shelf,footprint,54.,vec3(7.,17.*seeds));
            erosion+=detailBand*(.32*shelf+.17*ripple);
            // Erode the saddle, retain the sunlit bud. The smaller scale
            // dissolves with the ray cone rather than snapping by altitude.
            float scale=clamp(.32*spacing,65.,198.);
            // The light lattice resolves the parent thermal. Fine buds
            // belong to eye rays and their short-range receiver probes.
            float resolved=relief*detailBand*(1.-smoothstep(.16,.55,footprint/scale));
            if(resolved>.001) {
                vec3 domain3=nativeCloudDetailBasis*(ridge/scale)+vec3(11.*seeds,7.)
                            +vec3(.37*billow,.36*shelf,.39*edge);
                float bud=nativeThermalCluster(domain3);
                // Inverted cellular pockets open dry channels between lobes.
                // Twist only the second octave around the parent. Its amplitude
                // vanishes in the saturated centre and below a pixel footprint.
                float gap=.46-smoothstep(.05,.87,bud);
                float small=1.-smoothstep(.07,.24,footprint/scale);
                if(small>.001) {
                    vec3 curl=vec3(ripple-shelf,edge-billow,shelf+edge);
                    float pore=nativeThermalCluster(nativeCloudDetailBasis*domain3.zyx*2.54+
                                      .56*vec3(bud,shelf,ripple)+.66*curl);
                    float shell=1.-smoothstep(.38,.87,lobe-erosion);
                    gap+=small*shell*(.27-.61*smoothstep(.09,.77,pore));
                }
                erosion+=resolved*(.68+.23*physics.x)*gap;
            }
        }
        erosion+=resolvedCap*mix(.16,1.0,body)*((.16+(.42+.095*body)*shoulder)*(1.0-cap)-.065);
    }
#endif
    float eroded = max(0.0, lobe - erosion);
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Moist updrafts condense over a shorter distance than the broad
    // parent lobe. A soft knee preserves dilute outer filaments and avoids
    // turning a saturated core into a hard isosurface.
    float steep=resolvedCap*smoothstep(-.20,.62,local.y)*smoothstep(.035,.29,lobe);
    float liquid=eroded*smoothstep(.018,.27,eroded);
    eroded=mix(eroded,.34*eroded+.66*liquid*(1.+.68*exp(-1.8*eroded)),steep);
#endif
    float bulk = max(eroded * smoothstep(0.0, .09, eroded) * (1.20 + .45 * edge), .13 * tail);
    bulk *= max(.20, 1.0 + edgeBand * ((1.35 + .52 * closeWeight) * scallops +
        (.85 + .38 * closeWeight) * pores));
    float interiorBand = relief * smoothstep(.20, .66, lobe) * (1.0 - smoothstep(13.0, 52.0, footprint));
    float pocketDensity=0.0;
    if (interiorBand > .002) {
        vec3 pocket = vec3(along - (.16 + .04 * shear) * drift, .79 * offset.y, across);
        pocketDensity=nativeCloudDetail(nativeWeatherRegion()?weather:pocket,footprint,185.,
            nativeWeatherRegion()?vec3(3.8,6.4,8.):vec3(29.*seeds,8.));
    }
    // Entrainment connects dry hollows in the shoulder to denser ascending
    // condensate inside it. The bounded odd response redistributes density
    // about the coarse field. A shrinking ray footprint resolves these same
    // advected signals in both the visible extinction and the receiver light.
    float shoulder=relief*edgeBand;
    float turbulent=interiorBand*1.48*pocketDensity+
        shoulder*(.54*scallops+.22*pores);
    float relativeChange=.84*turbulent*inversesqrt(.088+turbulent*turbulent);
    float localChange=bulk*relativeChange;
    bulk+=localChange;
    if (fringe > .002) {
        // A finite footprint fades resolved tufts and threads into estimated
        // means. Advection follows published winds and age, independent of frames.
        float tuftWeight = 1.0 - smoothstep(18.0, 57.0, footprint);
        float threadWeight = 1.0 - smoothstep(4.5, 21.0, footprint);
        float tuft = .42;
        if (tuftWeight > 0.0) {
            vec3 billowPoint = vec3((along - (.22 + .06 * shear) * drift) / 64.0,
                                   (offset.y + .03 * across) / 38.0, across / 46.0);
            float noise = nativeCloudNoise(nativeCloudDetailBasis * billowPoint + vec3(17.0 * seeds, 9.0));
            tuft = mix(tuft, smoothstep(.36, .67, noise), tuftWeight);
        }
        float strand = .12;
        if (threadWeight > 0.0) {
            // The thin wind-aligned filaments curl across the coarser
            // turbulent layer. Their knots and gaps survive a close pass.
            vec3 thread = vec3((along - (.53 + .18 * shear) * drift) / 210.0,
                               (offset.y - .028 * along + .025 * across + 19.0 * billow) / 13.0,
                               (across - .045 * offset.y + 18.0 * edge) / 19.0);
            float noise = nativeCloudNoise(nativeCloudDetailBasis * thread + vec3(13.0 * seeds.y, 7.0, 23.0 * seeds.x));
            strand = mix(strand, smoothstep(.50, .72, noise) * (.56 + .85 * tuft), threadWeight);
        }
        float tuftScale=.17+1.36*tuft+1.35*strand;
        float loose = bulk * tuftScale +
                      (.042 + .022 * closeWeight) * strand * smoothstep(.004, .029, max(lobe, .23 * tail)) *
                      (1.0 - smoothstep(.09, .33, lobe));
        bulk = mix(bulk, loose, fringe);
        localChange*=mix(1.0,tuftScale,fringe);
    }
    // Liquid water builds up above the condensation base in the sheltered
    // updraft. Keep entrained edges dilute. Use the same multiplier on
    // the receiver and on the extinction sampled along sun and sky paths.
    float coreWater=1.0+.95*smoothstep(-.64,.24,local.y)*smoothstep(.08,.60,lobe);
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Break up thick, uniformly white caps while preserving thin filaments.
    coreWater*=max(.34,1.+capFlow*((.86+.54*physics.x)*lift-.24*(1.-physics.z)));
#endif
    bulk*=coreWater;
    localChange*=coreWater;
    localCondensate=cloud.centerExtinction.w*(1.0-stratiform)*(1.0-ice)*condensation*localChange;
    return cloud.centerExtinction.w * mix(mix(max(bulk * condensation, 0.0), sheet, stratiform),iceDensity,ice);
}

float nativeCloudDensity(NativeCloudObject cloud,vec3 point,float footprint,float relief,vec3 regime)
{
    float localCondensate;
    return nativeCloudDensity(cloud,point,footprint,relief,regime,localCondensate);
}

float nativeCloudDensity(NativeCloudObject cloud, vec3 point, float footprint)
{
    // The low-energy detail octaves are already filtered over the broader
    // optical probes used for shadows and the environment reflection map.
    return nativeCloudDensity(cloud, point, footprint, 0.0, nativeCloudWeatherProfile());
}

// Existing weather optical conversion: reference water content .003 kg/m3,
// effective droplet radius 12 micrometres, Qext 2, and visual scale 0.1.
float nativeCloudExtinction(float density)
{
    return density * .0375;
}

vec2 nativeCloudInterval(NativeCloudObject cloud, vec3 origin, vec3 direction, float pathEnd)
{
    if (cloud.centerExtinction.w <= 0.0 || pathEnd <= 0.0 ||
        any(lessThanEqual(cloud.radiiSeed.xyz, vec3(0.0))))
        return vec2(0.0);
    vec3 radii = max(cloud.radiiSeed.xyz, vec3(1.0));
    vec2 heading = nativeCloudHeading(cloud);
    vec3 offset = origin - cloud.centerExtinction.xyz;
    float reach = cloud.radiiSeed.w > 0.0 ? cloud.radiiSeed.w : 2.40 * max(radii.x, radii.z);
    vec2 interval = vec2(0.0, pathEnd);
    // Reject rays in the cheap chart-aligned horizontal bound before the
    // tighter yawed/sheared lobe bound.
    for (int axis = 0; axis < 3; axis += 2) {
        if (abs(direction[axis]) < 1e-7) {
            if (abs(offset[axis]) > reach)
                return vec2(0.0);
        } else {
            vec2 ends = (vec2(-reach, reach) - offset[axis]) / direction[axis];
            interval = vec2(max(interval.x, min(ends.x, ends.y)), min(interval.y, max(ends.x, ends.y)));
        }
    }
    if (interval.y <= interval.x)
        return vec2(0.0);
    vec3 localOrigin = nativeCloudShapePoint(offset, radii, heading);
    vec3 localDirection = nativeCloudShapePoint(direction, radii, heading);
    bool layered = cloud.windTime.y >= 1.0;
    vec3 lower = layered ? vec3(-1.18, -.82, -1.18) : nativeCloudShapeMin;
    vec3 upper = layered ? vec3(1.18, 1.14, 1.18) : nativeCloudShapeMax;
    for (int axis = 0; axis < 3; ++axis) {
        if (abs(localDirection[axis]) < 1e-10) {
            if (localOrigin[axis] < lower[axis] || localOrigin[axis] > upper[axis])
                return vec2(0.0);
        } else {
            vec2 ends = (vec2(lower[axis], upper[axis]) -
                         localOrigin[axis]) / localDirection[axis];
            interval = vec2(max(interval.x, min(ends.x, ends.y)), min(interval.y, max(ends.x, ends.y)));
        }
    }
    return interval.y > interval.x ? interval : vec2(0.0);
}

float nativeCloudShadowDepth(NativeCloudObject cloud, vec3 point, vec3 direction,
                            int samples, float minimumFootprint, vec3 regime)
{
    vec2 range = nativeCloudInterval(cloud, point, direction, 100000.0);
    float extent = range.y - range.x;
    if (extent <= 0.0)
        return 0.0;
    // Reallocate the same light samples towards the illuminated skin for
    // resolved clouds. Coarse rays still use the original quadratic grid.
    float closeWeight = 1.0 - smoothstep(16.0, 40.0, minimumFootprint);
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // The far boundary is a conservative empty-space bound. In a long
    // oblique chord even the first quadratic interval can straddle the
    // entire illuminated skin. Keep a near receiver sample and continue
    // integrating the remaining chord with the same number of probes.
    float skinM=clamp(.29*cloud.radiiSeed.y,45.0,140.0);
    float firstChord=extent/float(samples*samples);
    closeWeight=max(closeWeight,(1.0-cloud.windTime.y)*smoothstep(skinM,2.5*skinM,firstChord));
#endif
    float opticalDepth = 0.0;
    float last = range.x;
    for (int i = 1; i <= samples; ++i) {
        float fraction = float(i) / float(samples);
        float end = range.x + extent * fraction * fraction * mix(1.0, fraction, closeWeight);
        float footprint = max(minimumFootprint, .58 * (end - last));
        float density = nativeCloudDensity(cloud, point + direction * (.5 * (last + end)), footprint, 0.0, regime);
        opticalDepth += nativeCloudExtinction(density) * (end - last);
        if (opticalDepth >= 12.0) break;
        last = end;
    }
    return opticalDepth;
}

float nativeCloudShadowDepth(NativeCloudObject cloud, vec3 point, vec3 direction, int samples)
{
    return nativeCloudShadowDepth(cloud, point, direction, samples, 40.0, nativeCloudWeatherProfile());
}

float nativeCloudShadowDepth(NativeCloudObject cloud, vec3 point, vec3 direction)
{
    return nativeCloudShadowDepth(cloud, point, direction, 4);
}

float nativeCloudPhase(float cosine, float asymmetry)
{
    float square = asymmetry * asymmetry;
    float base = max(1.0 + square - 2.0 * asymmetry * cosine, .01);
    return (1.0 - square) / (base * sqrt(base));
}

float nativeCloudSkyPhase(float cosine, float snow)
{
    // Approximate a stronger forward lobe for the ice veil. Keep the
    // finite source and existing backscatter.
    return min(5.8, mix(nativeCloudPhase(cosine, -.24), nativeCloudPhase(cosine, mix(.66, .73, snow)), .79));
}

// Fraunhofer diffraction by a round water drop. q is the angular separation
// in first-minimum radii (1.22 lambda / diameter). Approximate 2 J1(x)/x
// up to its first zero, then retain the weak first secondary maximum.
vec3 nativeCloudDiffractionProfile(vec3 q)
{
    vec3 t=min(vec3(1),q*q);
    vec3 amplitude=(1.0-t)*(1.0+t*(-.8352+t*(.288-.055*t)));
    vec3 ring=clamp((q-1.0)/.831,0.0,1.0);
    // First secondary maximum is at 1.635 lambda/D, between the
    // first and second minima (1.220 and 2.233 lambda/D).
    ring=ring/(.693+.307*ring);
    ring=4.0*ring*(1.0-ring);
    return amplitude*amplitude+.0175*ring*ring;
}

// At fixed drop number, condensed liquid is proportional to D^3. The native
// cloud record carries normalized condensate, not a measured drop spectrum.
// Use cloud development and rain to interpolate in liquid-volume space; the
// same cloud has the same effective diameter from any camera or mirror ray.
float nativeCloudDropDiameterUm(NativeCloudObject cloud,float rain)
{
    float condensate=smoothstep(.018,.18,cloud.centerExtinction.w);
    float depth=smoothstep(75.0,720.0,cloud.radiiSeed.y);
    float growth=(.63+.20*depth)*condensate+.17*rain;
    return pow(mix(12.5*12.5*12.5,23.0*23.0*23.0,growth),1.0/3.0);
}

// Equal integrated energy in the RGB lobes produces a broader red edge.
const float nativeCloudDiffractionShare=.0014;
vec3 nativeCloudWaterCorona(float cosine,float pixelAngle,float rain,NativeCloudObject cloud)
{
    if(cosine<.972)return vec3(0);
    vec3 width=1.22*vec3(.65,.55,.46)/nativeCloudDropDiameterUm(cloud,rain);
    float lightRadius=.00465;
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    vec3 solar=voxelFrame.cloudSun.rgb;
    lightRadius=max(max(solar.r,solar.g),solar.b)<1.e-6?voxelFrame.atmosphere.w:voxelFrame.atmosphere.z;
#endif
    vec3 widthSquared=width*width+(.5*lightRadius*lightRadius+.25*pixelAngle*pixelAngle);
    vec3 q=sqrt(max(0.0,1.0-cosine*cosine)/widthSquared);
    // Two nearby sizes suppress vividly coloured rings from a fictitious
    // monodisperse cloud. The area factor preserves flux as the lobe shifts.
    const float small=.86, large=1.14;
    vec3 profile=.5*(small*small*nativeCloudDiffractionProfile(small*q)+
                     large*large*nativeCloudDiffractionProfile(large*q));
    return (16.0*nativeCloudDiffractionShare)*profile/widthSquared;
}

// Randomly oriented hexagonal crystals, refraction through two side faces.
// Ice Ih indices at 650, 550 and 450 nm from Warren & Brandt (2008).
// 2 asin(n sin(A/2)) - A is the minimum deflection for prism angle A.
const float nativeCloudIceHaloShare=.036;
vec3 nativeCloudIceHalo(float cosine,float pixelAngle)
{
    // Outside the broadened inner edge and the decaying outer skirt the
    // prism population contributes only to the ordinary cloud phase.
    if(cosine>cos(radians(18.0))||cosine<cos(radians(52.0)))return vec3(0);
    const vec3 minimum=2.0*asin(.5*vec3(1.3080,1.3110,1.3157))-radians(60.0);
    float lightRadius=.00465;
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    vec3 solar=voxelFrame.cloudSun.rgb;
    lightRadius=max(max(solar.r,solar.g),solar.b)<1.e-6?voxelFrame.atmosphere.w:voxelFrame.atmosphere.z;
#endif
    // Match radial variances of the source disc, pixel filter and a
    // 0.20 degree rms crystal imperfection with a triangular angular filter.
    float variance=.25*lightRadius*lightRadius+pixelAngle*pixelAngle/12.0;
    float halfWidth=sqrt(6.0*(variance+radians(.20)*radians(.20)));
    float angle=acos(clamp(cosine,-1.0,1.0));
    vec3 delta=angle-minimum;
    vec3 inner=max(delta-halfWidth,vec3(0)),mid=max(delta,vec3(0)),outer=max(delta+halfWidth,vec3(0));
    // The prism deviation near its minimum is quadratic in orientation.
    // Convolve its one-sided inverse-square-root density analytically.
    vec3 fold=(4.0/(3.0*halfWidth*halfWidth))*
        max(outer*sqrt(outer)-2.0*mid*sqrt(mid)+inner*sqrt(inner),vec3(0));
    const float tail=radians(6.0);
    // Spherical integral of exp(-x/tail)/sqrt(x), sin(minimum+x) kept to
    // first order. Cloud phase functions here have unit spherical mean.
    vec3 normalization=2.0/(sqrt(3.14159265*tail)*(sin(minimum)+.5*tail*cos(minimum)));
    return nativeCloudIceHaloShare*fold*exp(-mid/tail)*normalization*
        (1.0-smoothstep(radians(45.0),radians(52.0),angle));
}

uvec2 nativeCloudMask(uint count)
{
    uvec2 counts = uvec2(min(count, 32u), min(count - min(count, 32u), 32u));
    return uvec2(counts.x == 32u ? 0xffffffffu : (1u << counts.x) - 1u,
                 counts.y == 32u ? 0xffffffffu : (1u << counts.y) - 1u);
}

uint nativeCloudPopIndex(inout uvec2 mask)
{
    uint word = mask.x != 0u ? 0u : 1u;
    uint bit = uint(findLSB(mask[word]));
    mask[word] &= mask[word] - 1u;
    return word * 32u + bit;
}

#ifdef NATIVE_CLOUD_READ_TRANSPORT
// Keep the occupied-object mask valid until the next cloud-local grid
// face. The primary ray then pays for one occupancy lookup per crossed
// cell, shared by all of its quadrature taps. Intervals straddling a face
// still use the unculled candidate set and their original sample positions.
uvec2 nativeCloudCellMask(vec3 origin,vec3 direction,float cursor,float boundary,uvec2 segment,
                          out float validUntil)
{
    uvec2 occupied=segment;
    validUntil=boundary;
    const int n=nativeCloudTransportSize;
    while(any(notEqual(segment,uvec2(0)))) {
        uint slot=nativeCloudPopIndex(segment);
        if(slot>=voxelFrame.cloudHistorySampling.w)continue;
        NativeCloudObject cloud=NATIVE_CLOUD_OBJECT(slot);
        vec3 radii=max(vec3(1),cloud.radiiSeed.xyz);
        vec2 heading=nativeCloudHeading(cloud);
        vec3 scale=float(n)/(nativeCloudShapeMax-nativeCloudShapeMin);
        vec3 local=nativeCloudShapePoint(origin+direction*cursor-cloud.centerExtinction.xyz,radii,heading);
        vec3 grid=(local-nativeCloudShapeMin)*scale;
        if(any(lessThan(grid,vec3(0)))||any(greaterThan(grid,vec3(n))))continue;
        ivec3 cell=min(ivec3(grid),ivec3(n-1));
        vec3 velocity=nativeCloudShapePoint(direction,radii,heading)*scale;
        vec3 face=vec3(cell)+step(vec3(0),velocity);
        // A parallel ray stays in the same cell along that axis.
        vec3 ends=mix((face-grid)/mix(vec3(1),velocity,greaterThan(abs(velocity),vec3(1.e-12))),
            vec3(1.e20),lessThanEqual(abs(velocity),vec3(1.e-12)));
        validUntil=min(validUntil,cursor+max(0.0,min(ends.x,min(ends.y,ends.z))));
        ivec2 pixel=ivec2(nativeCloudMaskColumn(cell.xy),nativeCloudNoiseRows+int(slot)*n+cell.z);
        uint mask=uint(texelFetch(cloudTransportField,pixel,0).r);
        if((mask&(1u<<uint(cell.x&7)))==0u)
            occupied[slot>>5u]&=~(1u<<(slot&31u));
    }
    return occupied;
}
#endif

float nativeCloudSampleRay(vec3 point, float footprint,
                           NATIVE_CLOUD_ARRAY_PARAMETER
                           uvec2 candidates,out int dominant,float relief,vec3 regime,out float localCondensate)
{
    dominant = -1;
    localCondensate=0.0;
    float density = 0.0;
    // Preserve a single parcel exactly. A density-weighted partition of
    // unity rounds the crease where two lobes exchange ownership without
    // summing their shared water twice. Apply identical weights to dSigma.
    vec3 moments=vec3(0);
    while (any(notEqual(candidates, uvec2(0u)))) {
        uint index = nativeCloudPopIndex(candidates);
        NativeCloudObject object=NATIVE_CLOUD_OBJECT(index);
        float localChange;
        float value = nativeCloudDensity(object,point,footprint,relief,regime,localChange);
        float v2=value*value;
        moments+=v2*v2*vec3(value,localChange,1.);
        if (value > density) {
            density = value;
            dominant = int(index);
            localCondensate=localChange;
        }
    }
    if(moments.z>1.e-25 && moments.z>(density*density)*(density*density)) {
        localCondensate=moments.y/moments.z;
        density=moments.x/moments.z;
    }
    return density;
}

float nativeCloudSampleRay(vec3 point, float footprint,
                           NATIVE_CLOUD_ARRAY_PARAMETER
                           uvec2 candidates,out int dominant,float relief,vec3 regime)
{
    float localCondensate;
    return nativeCloudSampleRay(point,footprint,NATIVE_CLOUD_ARRAY_ARGUMENT candidates,dominant,relief,regime,localCondensate);
}

float nativeCloudSampleRay(vec3 point,float footprint,
                           NATIVE_CLOUD_ARRAY_PARAMETER
                           uvec2 candidates, out int dominant)
{
    return nativeCloudSampleRay(point, footprint, NATIVE_CLOUD_ARRAY_ARGUMENT candidates, dominant, 0.0,
                                nativeCloudWeatherProfile());
}

// Select a small conservative set of upstream clouds once per visible cloud.
// Each shading point still integrates the actual paths through those objects.
ivec2 nativeCloudLightBlockers(NATIVE_CLOUD_ARRAY_PARAMETER int dominant, uint count, vec3 direction)
{
#ifdef NATIVE_CLOUD_GLOBAL_BLOCKERS
    uint encoded = NATIVE_CLOUD_GLOBAL_BLOCKERS[dominant];
    return ivec2(encoded & 255u, (encoded >> 8u) & 255u) - 1;
#else
    ivec2 indices = ivec2(-1);
    NativeCloudObject cloud = NATIVE_CLOUD_OBJECT(dominant);
    float radius = length(vec2(max(cloud.radiiSeed.w, 2.4 * max(cloud.radiiSeed.x, cloud.radiiSeed.z)),
                               1.9 * cloud.radiiSeed.y));
    vec2 scores = vec2(1.e10);
    for (uint i = 0u; i < count; ++i) {
        if (int(i) == dominant) continue;
        NativeCloudObject candidate = NATIVE_CLOUD_OBJECT(i);
        vec3 delta = candidate.centerExtinction.xyz - cloud.centerExtinction.xyz;
        float along = dot(delta, direction);
        float reach = length(vec2(max(candidate.radiiSeed.w, 2.4 * max(candidate.radiiSeed.x, candidate.radiiSeed.z)),
                                  1.9 * candidate.radiiSeed.y));
        if (along < -reach || along > 28000.0) continue;
        vec3 transverse = delta - direction * along;
        float distance = length(transverse);
        if (distance > radius + reach) continue;
        float score = distance / max(reach, 1.0) + .12 * max(along, 0.0) / max(radius + reach, 1.0);
        if (score < scores.x) {
            scores.y = scores.x; indices.y = indices.x;
            scores.x = score; indices.x = int(i);
        } else if (score < scores.y) {
            scores.y = score; indices.y = int(i);
        }
    }
    return indices;
#endif
}

// Four equal-solid-angle escape directions in cloud-local metres.
// The tetrahedron has zero first moment and isotropic second moment. A
// constant density therefore has no artificial light-facing "normal".
vec3 nativeEscapeAxis(int i) {
    const vec3 axis[4]=vec3[4](vec3(1,1,1),vec3(-1,1,-1),vec3(1,-1,-1),vec3(-1,-1,1));
    return axis[i]*.577350269;
}
vec4 nativeEscapeMoments(vec4 tau) {
    vec4 open=exp(-max(tau,vec4(0)));
    vec3 first=vec3(0);
    for(int i=0;i<4;++i)first+=nativeEscapeAxis(i)*open[i];
    return vec4(.75*first,.25*dot(open,vec4(1)));
}

// The long path already comes from the light lattice. Resolve only its
// receiver end and the angular distribution of the diffuse escape paths.
// Scale the stencil with the optical mean free path, not the march step.
vec4 nativeCloudNeighbourhood(NativeCloudObject cloud,vec3 p,float sigma,float footprint,
                             vec3 sun,vec3 regime,inout vec2 depth) {
    float reach=min(clamp(.16*cloud.radiiSeed.y,12.,96.),1.12/max(.0005,sigma));
    float weight=(1.-nativeCloudIceWeight(cloud))*smoothstep(.00009,.0014,sigma)*
                 (1.-smoothstep(.5,1.9,footprint/reach));
    if(weight<.001)return vec4(0,0,0,1);
    // The diffuse atlas carries the long-range field. Estimate the
    // receiver gradient only from the lobes and advected entrainment band,
    // without rebuilding the full density and all its octaves 14 times.
    vec3 radii=max(vec3(1),cloud.radiiSeed.xyz);
    vec2 h=nativeCloudHeading(cloud);
    vec3 offset=p-cloud.centerExtinction.xyz;
    vec2 flow=length(cloud.windTime.xz)>.001?normalize(cloud.windTime.xz):h;
    vec2 transverse=vec2(-flow.y,flow.x);
    vec2 seed=clamp(cloud.shape.zw,vec2(0),vec2(1));
    float inner=min(reach,max(2.4*footprint,clamp(.052*radii.y,9.,32.)));
    float drift=length(cloud.windTime.xz)*max(0.,cloud.windTime.w);
    float sheet=clamp(cloud.windTime.y,0.,1.);
    float shallow=(1.-smoothstep(.13,.32,radii.y/min(radii.x,radii.z)))*
                  (1.-max(sheet,max(regime.x,regime.y)));
    vec4 relative=vec4(0);
    for(int i=0;i<4;++i) {
        vec3 q=offset+inner*nativeEscapeAxis(i);
        vec3 local=nativeCloudShapePoint(q,radii,h);
        float lobe=nativeCloudLobes(local,vec3(0),radii,seed,sheet,shallow).x;
        vec3 ridge=vec3(dot(q.xz,flow)-.074*drift,.80*q.y,dot(q.xz,transverse));
        float shelf=nativeCloudDetail(ridge,footprint,142.,vec3(14.*seed,13.));
        float ripple=nativeCloudDetail(ridge.yzx+45.*shelf,footprint,54.,vec3(7.,17.*seed));
        relative[i]=max(.0,lobe-.32*shelf-.17*ripple);
    }
    float mean=.25*dot(relative,vec4(1));
    vec4 density=max(vec4(0),sigma+(relative-mean)*nativeCloudExtinction(cloud.centerExtinction.w));
    vec4 optical=inner*(.25*sigma+.75*density);
    // One sunward receiver probe refines the long path only where the
    // beam still contributes. Keep the transition independent of step size.
    float lit=1.-smoothstep(1.6,4.8,depth.x);
    float solar=0.;
#ifdef NATIVE_CLOUD_READ_TRANSPORT
    // Project the same four measured densities onto the sun direction.
    // The tetrahedral stencil recovers an affine field exactly. Limit the
    // prediction at sharp fronts and never extrapolate past the stencil.
    float alongSun=0.;
    for(int i=0;i<4;++i)alongSun+=.75*dot(nativeEscapeAxis(i),sun)*(density[i]-sigma);
    solar=lit*inner*(.35*sigma+clamp(alongSun,-sigma,sigma));
#else
    if(lit>.001) {
        float sampleM=min(reach,max(inner,48.));
        float sampled=nativeCloudExtinction(nativeCloudDensity(cloud,p+sampleM*sun,
            max(footprint,.12*sampleM),.84,regime));
        solar=lit*sampleM*(sampled-.65*sigma);
    }
#endif
    // The coarse light lattice resolves the broad silhouette. Reconstruct
    // the receiver-facing slope from differential optical depth, including
    // the fraction of the sky hidden behind the lip. A smooth denominator
    // suppresses gradients where extinction is too small to define a lip.
    vec4 nearMoment=nativeEscapeMoments(optical);
    vec3 slope=nearMoment.xyz*inversesqrt(.0064+dot(nearMoment.xyz,nearMoment.xyz));
    float cumulus=1.-cloud.windTime.y;
    float skin=weight*cumulus*smoothstep(.012,.12,sigma*reach)*
               (1.-smoothstep(.42,1.,footprint/inner));
    vec2 facing=vec2(dot(slope,sun),slope.y);
    vec2 shelter=vec2(.97,.60)*max(-facing,vec2(0))-.24*max(facing,vec2(0));
    vec2 nearPath=vec2(solar,-.54*nearMoment.y);
    depth=max(vec2(0),depth+weight*(1.-.64*sheet)*clamp(nearPath,vec2(-.40),vec2(1.32))
                   +skin*shelter);
    float enclosed=exp(-min(1.8,reach*sigma));
    nearMoment.w=mix(nearMoment.w,enclosed,.52);
    return mix(vec4(0,0,0,1),nearMoment,weight);
}

// First angular moment of the multiply scattered field. The monopole
// carries sky and ground bounce, the direction-dependent part integrates
// to zero over the sphere. Do not modulate the direct halo or the opacity.
vec3 nativeCloudDiffuseTransport(vec3 multiple,vec3 sky,vec3 ground,vec3 ray,vec3 sun,
                                 vec2 depth,vec4 escape,float inside,float water) {
    float closed=clamp(1.-escape.w,0.,1.);
    float optical=1.-exp(-.48*depth.x-.31*depth.y);
    float body=water*smoothstep(.018,.32,closed);
    float skyPath=exp(-.14*depth.y);
    float sunPath=exp(-.22*depth.x);
    // A gradient toward an illuminated gap admits neighbouring light.
    float side=dot(escape.xyz,sun);
    float openings=clamp(1.38*side+.70*escape.y,-.57,.46);
    float skyOcclusion=1.-exp(-.84*depth.y-.36*depth.x);
    float exposed=water*(1.-inside)*smoothstep(.06,.45,closed);
    float fill=max(.18,1.+body*(openings*(.72+.28*sunPath)-.43*closed*optical)
                        -.39*exposed*skyOcclusion*(1.-max(0.,openings)));
    // Use spectral sky irradiance rather than grey solar diffusion for
    // the return from sheltered facets. Keep chromatic adaptation neutral
    // in luminance and bounded for strongly coloured twilight.
    const vec3 Y=vec3(.2126,.7152,.0722);
    float skyY=dot(sky,Y);
    vec3 chroma=clamp(sky/max(skyY,.00001),vec3(.62),vec3(1.52));
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Preserve the actual zenith colour on the ceiling, even when the
    // hemispherical integral is dominated by a bright, neutral horizon.
    vec3 upper=voxelFrame.zenith.rgb;
    float upperY=dot(upper,Y);
    float ceiling=clamp(.58+.42*ray.y+.34*escape.y,0.,1.);
    chroma=mix(chroma,clamp(upper/max(.00001,upperY),vec3(.62),vec3(1.52)),
               ceiling*mix(.48,.88,inside)*smoothstep(.00001,.00025,upperY));
#endif
    vec3 adapted=chroma*(dot(multiple,Y)/max(.6,dot(chroma,Y)));
    float shade=water*optical*max(body*(1.-sunPath),.78*inside)*smoothstep(.00001,.00025,skyY);
    multiple=mix(multiple,adapted,shade*mix(.46,.78,inside));
    vec3 flux=(sky-ground)/max(sky+ground,vec3(1.e-6));
    // Diffusion weakens the beam but retains the vertical gradient
    // between the illuminated ceiling and the lower boundary.
    vec3 moment=flux*(ray.y*mix(skyPath,1.,.86*inside)+.91*dot(ray,escape.xyz))+
                vec3(.41*dot(ray,sun)*sunPath);
    float phaseWeight=water*optical*mix(.12,1.18,inside);
    return multiple*fill*(1.+clamp(moment,vec3(-.64),vec3(.64))*phaseWeight);
}

vec3 nativeCloudSourceComponents(float sunDepth, float ambientDepth, float localDepth, float phase,
                       vec3 sunRadiance, vec3 skyRadiance, vec3 groundRadiance, float stratiform,
                       float inside, vec2 precipitation,vec3 waterCorona,vec3 iceHalo,float iceFraction,out vec3 directScatter)
{
    // Beer attenuation for the first scatter. Successive scattering orders
    // use broader lobes and longer penetration lengths for water droplets.
    float opticalFill = 1.0 - exp(-1.1 * (sunDepth + localDepth));
    float water=(1.0-iceFraction)*(1.0-smoothstep(.01,.22,precipitation.y))*(1.0-.82*precipitation.x);
    float dropletPhase=min(phase, mix(2.8, 4.2, opticalFill));
    // Only the direct single-scatter term can form a coherent halo.
    // Both the incident path and the later integration towards the eye
    // attenuate it. Diffuse multiple scattering carries no ring.
    vec3 single=.67*exp(-sunDepth)*(dropletPhase*(1.0-nativeCloudDiffractionShare*water-
        nativeCloudIceHaloShare*iceFraction)+water*waterCorona+iceFraction*iceHalo);
    float broad = .22 * (.85 + .15 * phase) * exp(-.39 * sunDepth);
    // Approximate the higher orders with progressively wider transport
    // lobes. Partition the existing .11 energy budget; a sheltered core
    // receives less of the diffuse return than a sunlit upper surface.
    float escapeDepth=min(ambientDepth,sunDepth);
    float enclosureDepth=.68*sunDepth+.32*ambientDepth;
    float deep=.067*exp(-.19*sunDepth)+.030*exp(-.105*enclosureDepth)+
               .013*exp(-.062*enclosureDepth-.065*escapeDepth);
    float openSky = exp(-.69 * ambientDepth);
    // Repeated scattering carries diffuse daylight under an extended
    // ceiling. A soft transport lobe gives thin sheets more fill than
    // optically deep rain clouds without bringing their direct sun back.
    float skyFill = .08 + .09*exp(-.19*ambientDepth) + .83 * openSky;
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    // Sky radiance contains a circumsolar component. Its escape path into
    // a sun-facing crown differs from that on the far side of a turret.
    // Reuse both measured optical depths so diffuse fill retains relief.
    float directionalSky=1.0-exp(-max(0.0,sunDepth-ambientDepth));
    skyFill*=1.0-.36*directionalSky*(1.0-stratiform)*water*
        smoothstep(.002,.08,dot(sunRadiance,vec3(.2126,.7152,.0722)));
#endif
    float rain = precipitation.x;
    float snow = precipitation.y;
    if (stratiform > 0.0) {
        float escape = .16 + .10 * rain - .025 * snow;
        float base = .26 - .11 * rain + .04 * snow;
        float deckSky = base + (.84 - base) * exp(-escape * ambientDepth) + .16 * openSky;
        skyFill = mix(skyFill, deckSky, stratiform);
    }
    float groundFill = .09 + .17 * (1.0 - openSky);
    groundFill *= 1.0 - .22 * rain * stratiform * (1.0 - openSky);
    if (inside > 0.0) {
        // Exposed wisps receive most of the incident sky. In an optically
        // thick body the diffuse component decays with the traced escape
        // depth, and nearby condensate attenuates ground bounce as well.
        float localOpacity = 1.0 - exp(-6.5 * localDepth);
        float escape=exp(-.33*ambientDepth);
        float interiorSky=.019+.128*exp(-.151*ambientDepth)+.276*escape+.577*openSky;
        // The upper hemisphere is cool in deep shade. Attenuate the
        // ground term separately so a cavity keeps its warm side light.
        skyFill = mix(skyFill, interiorSky, inside * localOpacity);
        groundFill *= 1.0 - .48 * inside * localOpacity * (1.0 - openSky);
    }
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
    float loaded=voxelFrame.cloudPhysics.w*(1.-iceFraction);
    float trapped=1.-exp(-.38*ambientDepth-.18*sunDepth);
    float loss=trapped*(.17+.28*loaded);
    // Higher orders become less directional and more susceptible to
    // absorption. Keep the single-scattered diffraction term independent.
    deep*=1.-loss;
    broad*=1.-.48*loss;
    skyFill*=1.-.60*loss;
#endif
    // An overhead transmittance is not a hemisphere integral. Include
    // oblique paths through the layer (cosine-weighted two-stream closure).
    // A gap toward the sun lets diffuse photons enter even if zenith is
    // closed. Keep this separate from the collimated solar lobe.
    float closed=1.-openSky;
    float body=water*opticalFill*(1.-.45*stratiform);
    float gap=exp(-.40*sunDepth);
    float slant=exp(-.72*ambientDepth);
    float shelter=body*closed;
    skyFill*=1.-shelter*(.36*(1.-slant)+.19*(1.-gap));
    groundFill*=1.-.24*shelter;
    // Redirect part of the broad lobe along indirect escape paths.
    // Deep diffusion has a longer mean path and weaker directionality.
    float solarOcclusion=1.-gap;
    float redistributed=body*.37*solarOcclusion;
    deep+=broad*redistributed*(.24+.62*openSky);
    broad*=1.-redistributed;
    float enclosure=inside*closed*(1.-exp(-4.*localDepth));
    vec3 diffuseTint=mix(vec3(1),vec3(.80,.91,1.03),enclosure);
    directScatter=sunRadiance*single;
    return directScatter + sunRadiance * opticalFill * (broad + deep) +
           skyRadiance * skyFill * diffuseTint +
           groundRadiance * groundFill;
}

vec3 nativeCloudPathDepth(NATIVE_CLOUD_ARRAY_PARAMETER NativeCloudObject cloud, ivec2 blockers,
                          vec3 point, vec3 sunlight, bool hasSunlight, float footprint, vec3 regime)
{
    bool resolved=footprint<40.0;
    float opticalDepth = 0.0, sunwardDepth = 0.0;
    if (hasSunlight) {
        opticalDepth = nativeCloudShadowDepth(cloud, point, sunlight, resolved?5:3, footprint, regime);
        sunwardDepth = opticalDepth;
        for (int blocker = 0; blocker < 2 && opticalDepth < 10.0; ++blocker) {
            int index = blockers[blocker];
            if (index < 0) continue;
            NativeCloudObject neighbor = NATIVE_CLOUD_OBJECT(index);
            float depth = nativeCloudShadowDepth(neighbor, point, sunlight, resolved?3:2, footprint, regime);
            opticalDepth += depth * mix(.67, 1.0, smoothstep(.2, .9,
                length(neighbor.centerExtinction.xyz - cloud.centerExtinction.xyz) /
                max(1.0, neighbor.radiiSeed.w + cloud.radiiSeed.w)));
        }
    }
    float skyDepth = nativeCloudShadowDepth(cloud, point, vec3(0.0, 1.0, 0.0), resolved ? 3 : 2, footprint, regime);
    return vec3(opticalDepth,skyDepth,sunwardDepth);
}

vec2 nativeCloudLightFromDepth(vec3 pathDepth,vec3 sunlight,bool hasSunlight,float inside)
{
    float skyDepth=pathDepth.y;
    if (hasSunlight && inside > 0.0) {
        // The local optical ray towards the sun also samples the brighter
        // hemisphere of the sky. Reuse it as a second escape direction for
        // diffuse light without tracing another ray or moving the probes.
        const float diffuseRate = .56;
        float sunwardWeight = .32 * inside * smoothstep(.04, .32, sunlight.y);
        float transmission = mix(exp(-diffuseRate * skyDepth), exp(-diffuseRate * pathDepth.z), sunwardWeight);
        skyDepth = -log(max(1.e-5, transmission)) / diffuseRate;
    }
    return vec2(pathDepth.x, skyDepth);
}

vec2 nativeCloudLightSample(NATIVE_CLOUD_ARRAY_PARAMETER NativeCloudObject cloud,ivec2 blockers,
                            vec3 point,vec3 sunlight,bool hasSunlight,float footprint,float inside,vec3 regime)
{
    vec3 pathDepth=nativeCloudPathDepth(NATIVE_CLOUD_ARRAY_ARGUMENT cloud,blockers,point,sunlight,hasSunlight,footprint,regime);
    return nativeCloudLightFromDepth(pathDepth,sunlight,hasSunlight,inside);
}

#ifdef NATIVE_CLOUD_READ_TRANSPORT
// Two bilinear reads from adjacent height slices provide a trilinear sample
// in cloud-local metres. Lattice nodes store sun-path, upward and sunward
// escape depths before any observer or weather lighting is applied.
vec4 nativeDiffuseLookup(vec3 uv,int slot,vec2 extent,int bank) {
    vec3 p=clamp(uv*vec3(diffusionSize)-.5,vec3(0),vec3(diffusionSize-1));
    int y=min(int(p.y),diffusionSize.y-2);
    vec2 a=vec2(diffusionAddress(ivec3(0,y,0),slot,bank))+p.xz+.5;
    vec2 b=vec2(diffusionAddress(ivec3(0,y+1,0),slot,bank))+p.xz+.5;
    return mix(textureLod(cloudTransportField,a/extent,0.),
               textureLod(cloudTransportField,b/extent,0.),p.y-float(y));
}

// Broad diffuse return is filtered in transmitted energy. Keep the
// sharp directional moment and local extinction at the finer scale.
vec4 cloudBankLookup(vec3 uv,int slot,vec2 extent) {
    vec3 p=clamp(uv*vec3(cloudBankSize)-.5,vec3(0),vec3(cloudBankSize-1));
    int y=min(int(p.y),cloudBankSize.y-2);
    vec2 a=vec2(cloudBankAddress(ivec3(0,y,0),slot))+p.xz+.5;
    return mix(textureLod(cloudTransportField,a/extent,0.),
               textureLod(cloudTransportField,(a+vec2(0,5))/extent,0.),p.y-float(y));
}

float nativeCloudCachedDepth(NativeCloudObject cloud,int slot,vec3 point,float footprint,float contribution,float grazing,out vec3 depth,out vec4 diffuse,out vec4 flux)
{
    depth=vec3(0);
    diffuse=vec4(-1);
    flux=vec4(0);
    if(uint(slot)>=voxelFrame.cloudHistorySampling.w)return 0.0;
    vec3 radii=max(vec3(1),cloud.radiiSeed.xyz);
    vec3 local=nativeCloudShapePoint(point-cloud.centerExtinction.xyz,radii,nativeCloudHeading(cloud));
    vec3 uv=(local-nativeCloudShapeMin)/(nativeCloudShapeMax-nativeCloudShapeMin);
    if(any(lessThan(uv,vec3(0)))||any(greaterThan(uv,vec3(1))))return 0.0;
    vec2 extent=vec2(textureSize(cloudTransportField,0));

    const float n=float(nativeCloudTransportSize);
    vec3 gridMax=vec3(nativeCloudTransportGrid(slot)-1);
    vec3 coordinate=uv*gridMax;
    float slice=min(floor(coordinate.y),n-2.0);
    vec2 base=(vec2(coordinate.x+slice*n,coordinate.z+float(nativeCloudNoiseRows)+float(slot)*n)+.5)/extent;
    vec4 low=textureLod(cloudTransportField,base,0);
    vec4 high=textureLod(cloudTransportField,base+vec2(n/extent.x,0),0);
    // In two-tap integration the weighted midpoint can fall into a gap
    // between clouds. A rejected transport block is not a lit receiver.
    // Fall back to the direct path rather than blending a zero optical depth.
    if(min(low.a,high.a)<0.0)return 0.0;
    diffuse=nativeDiffuseLookup(uv,slot,extent,1);
    flux=nativeDiffuseLookup(uv,slot,extent,0);
    depth=mix(low.rgb,high.rgb,coordinate.y-slice);
    float shelter=smoothstep(.54,3.8,.68*depth.x+.32*depth.y);
    if(shelter>.001) {
        vec4 bank=cloudBankLookup(uv,slot,extent);
        // Exchange only scattered light. Damp distant openings behind
        // dense intervening water to avoid a uniformly bright interior.
        float path=clamp(.13*radii.y,16.,112.);
        float occlusionPath=path*max(0.,diffuse.w-bank.w);
        float coupling=shelter*exp(-.44*occlusionPath);
        diffuse.rgb=mix(diffuse.rgb,bank.rgb,vec3(.24,.39,.18)*coupling);
    }
    // Reject sharp interfaces in the bounded transmitted signal, including
    // vertical cell boundaries between neighbouring workgroups.
    vec3 delta=abs(exp(-.65*low.rgb)-exp(-.65*high.rgb));
    float slope=max(max(low.a,high.a),max(max(delta.x,delta.y),delta.z));
    // Receiver density controls extinction, not the accuracy of an optical
    // path lookup. A thin wisp in smooth illumination can use the same
    // solution as the cloud body. Refine actual changes of transmission.
    // A filtered light probe spans several atlas nodes when the chord
    // is long. Reintegrate sharp interfaces for resolved probes; trust
    // the cached path more as the longitudinal support grows.
    vec3 spacing=radii*(nativeCloudShapeMax-nativeCloudShapeMin)/gridMax;
    float span=footprint/max(1.0,min(spacing.x,min(spacing.y,spacing.z)));
    float filtered=smoothstep(.50,1.75,span);
    float variation=smoothstep(mix(.24,.39,filtered),mix(.47,.64,filtered),slope);
    // The correction only changes this sample's scattered light. Weight
    // its refinement by the share that actually reaches the observer.
    float resolved=smoothstep(.24,.47,slope);
    // Bound refinement by the actual error reaching the eye. Even a sharp
    // lattice gradient at the back of an opaque cloud has little influence.
    // Contribution depends on entry distance and step length. Using
    // it to select between two light estimators imprints the step grid
    // onto dense towers. Choose by local spatial variation instead.
    // Reconstruct broad variation in transmitted flux rather than
    // interpolating optical depth across a sun/shadow discontinuity.
    // Reserve the secondary march for genuinely unresolved boundaries.
    float correction=mix(resolved,variation,grazing);
    vec3 transmitted=mix(exp(-low.rgb),exp(-high.rgb),coordinate.y-slice);
    depth=mix(depth,-log(max(transmitted,vec3(1.e-7))),.67*correction);
    // Coarse intervals already average several lattice nodes. Only an
    // unresolved light boundary warrants a second march there.
    float broad=smoothstep(90.,280.,radii.y);
    correction*=smoothstep(.44+.23*broad+.07*filtered,.82+.15*broad+.025*filtered,slope);
    // Skip the expensive secondary traversal for sub-percent corrections,
    // with continuous weight as it comes back into use.
    return 1.0-correction*smoothstep(.005,.025,correction);
}
#endif

// Ray direction is camera to scene. The endpoint is a distance in metres,
// typically the reconstructed opaque surface distance or the sky far range.
// A tile culler may pass a conservative bit for each potentially visible
// cloud. An all-zero mask skips the per-ray candidate traversal altogether.
NativeCloudVolume nativeMarchClouds(vec3 rayOrigin, vec3 rayDirection, float pathEnd,
                                  float simulationTime, uint objectCount,
                                  NATIVE_CLOUD_ARRAY_PARAMETER
                                  vec3 sunDir, vec3 sunRadiance, vec3 skyRadiance, vec3 groundRadiance,
                                  float angularFootprint, uvec2 activeObjects)
{
    NativeCloudVolume result = NativeCloudVolume(vec3(0.0), 1.0, 0.0, 0xffffffffu, 0.0);
    uvec2 search = activeObjects & nativeCloudMask(objectCount);
    float raySquared = dot(rayDirection, rayDirection);
    if (pathEnd <= 0.0 || raySquared < 1e-10 || all(equal(search, uvec2(0u))))
        return result;
    vec3 direction = rayDirection * inversesqrt(raySquared);
    float sunSquared = dot(sunDir, sunDir);
    vec3 sunlight = sunSquared > 1e-10 ? sunDir * inversesqrt(sunSquared) : vec3(0.0, 1.0, 0.0);

    vec2 intervals[NATIVE_CLOUD_CAPACITY];
    uvec2 candidates = uvec2(0u);
    float first = pathEnd, last = 0.0, summedExtent = 0.0;
    while (any(notEqual(search, uvec2(0u)))) {
        uint index = nativeCloudPopIndex(search);
        vec2 interval = nativeCloudInterval(NATIVE_CLOUD_OBJECT(index), rayOrigin, direction, pathEnd);
        if (interval.y <= interval.x)
            continue;
        intervals[index] = interval;
        candidates[index >> 5u] |= 1u << (index & 31u);
        first = min(first, interval.x);
        last = max(last, interval.y);
        summedExtent += interval.y - interval.x;
    }
    if (first >= last)
        return result;

    vec3 regime = nativeCloudWeatherProfile();
    float inside = 0.0;
    if (first < .01) {
        int observerCloud;
        float density = nativeCloudSampleRay(rayOrigin, 20.0,
            NATIVE_CLOUD_ARRAY_ARGUMENT candidates, observerCloud, 0.0, regime);
        inside = smoothstep(.010, .067, density);
    }

    float cosine = clamp(dot(direction, sunlight), -1.0, 1.0);
    vec2 cloudPrecipitation = regime.xy;
    float phase = nativeCloudSkyPhase(cosine, cloudPrecipitation.y);
    vec3 waterCorona=vec3(0);
    vec3 iceHalo=vec3(0);
    bool needIceHalo=true;
    int coronaCloud=-1;
    vec3 receiverSky=skyRadiance;
    bool hasSunlight = nativeCloudIlluminates(sunRadiance);

    float cursor = first;
    float traversed = 0.0, ownershipMargin = 0.0;
    // Near an object keep a short step budget for its wisps. Distant
    // rays integrate a filtered signal, so spend the remaining budget
    // on the occupied span rather than repeating sub-footprint samples.
    int maxSteps = int(mix(156.0, 74.0, smoothstep(750.0, 7600.0, first)));
    // Once the ray cone covers a broad cloud feature, longitudinal samples
    // below that footprint repeat filtered density. Keep the close/edge
    // budget unchanged, but lower the cap for distant wide rays; this is the
    // expensive path in the half-resolution raster and does not alter the
    // authored voxel field or the thin-edge fallback.
    float resolvedFootprint=angularFootprint*first;
    maxSteps=int(mix(float(maxSteps),max(32.0,.64*float(maxSteps)),
        smoothstep(28.0,120.0,resolvedFootprint)));
    int integrated = 0, illuminatedCloud = -1;
    ivec2 blockers = ivec2(-1);
    float lightStride = mix(22.0, 86.0, smoothstep(620.0, 5300.0, first));
    float lightFootprint = mix(25.0, 62.0, smoothstep(28.0, 122.0, lightStride));
    float topView = smoothstep(.32, .82, -direction.y) * smoothstep(650.0, 2600.0, first);
    // A horizontal observer can resolve the sides of convective towers
    // at several km. Use the angular footprint for flank detail too.
    float flankView=(1.0-smoothstep(.16,.56,abs(direction.y)))*
        (1.0-max(regime.x,regime.y));
    float resolvedCrown = topView * (1.0 - smoothstep(18.0, 52.0, angularFootprint * first));
    // From above, sunlit shoulders and the gaps between them still span
    // many pixels at several kilometres. Preserve that range of shadow
    // depths while filtering the smaller density noise at its own scale.
    lightStride = mix(lightStride, max(48.0, .63 * lightStride), resolvedCrown);
    lightFootprint = mix(lightFootprint, max(42.0, .77 * lightFootprint), resolvedCrown);
    float lightCell = 0.0;
    vec2 lightLow = vec2(0.0), lightHigh = vec2(0.0);
    uvec2 segmentObjects = uvec2(0u);
    float boundary = first;
#ifdef NATIVE_CLOUD_READ_TRANSPORT
    uvec2 occupiedObjects=uvec2(0);
    float cellEnd=first;
    float priorSigma=0.,stableBody=0.;
    float grazing=0.0;
#endif
    // All sample positions depend on view geometry and the authored weather
    // snapshot. Playback, capture and paused views use the same integration.
    for (int i = 0; i < 2 * NATIVE_CLOUD_CAPACITY + maxSteps && integrated < maxSteps &&
                    cursor < last && result.transmittance > .002; ++i) {
        // The active volumes can only change at an entry or exit. Retain
        // the same set during fine integration steps inside that segment.
        if (cursor >= boundary) {
            segmentObjects = uvec2(0u);
            boundary = last;
#ifdef NATIVE_CLOUD_READ_TRANSPORT
            priorSigma=stableBody=0.;
            grazing=(1.0-smoothstep(.50,.82,abs(direction.y)))*(1.0-max(regime.x,regime.y));
#endif
            uvec2 remaining = candidates;
            while (any(notEqual(remaining, uvec2(0u)))) {
                uint index = nativeCloudPopIndex(remaining);
                vec2 interval = intervals[index];
                if (interval.y <= cursor) {
                    candidates[index >> 5u] &= ~(1u << (index & 31u));
                    continue;
                }
                if (interval.x <= cursor) {
                    segmentObjects[index >> 5u] |= 1u << (index & 31u);
#ifdef NATIVE_CLOUD_READ_TRANSPORT
                    NativeCloudObject chordCloud=NATIVE_CLOUD_OBJECT(index);
                    float eyeHeight=abs(rayOrigin.y-chordCloud.centerExtinction.y)/max(1.0,chordCloud.radiiSeed.y);
                    // A horizontal line of sight from above a low deck can
                    // still cross its thin crown. Keep the resolved march.
                    grazing=min(grazing,(1.0-chordCloud.windTime.y)*(1.0-smoothstep(.85,1.7,eyeHeight)));
#endif
                }
                boundary = min(boundary, interval.x > cursor ? interval.x : interval.y);
            }
        }
        if (all(equal(segmentObjects, uvec2(0u)))) {
            cursor = boundary;
            continue;
        }
        // Reserve short steps near the eye, then factor the outstanding
        // occupied span into the budget. A long grazing ray cannot spend
        // every sample in the first thin shell and drop the cloud behind it.
        float nearDetail = (1.0 - smoothstep(160.0, 640.0, cursor)) *
                           (1.0 - smoothstep(.34, .61, float(integrated) / float(maxSteps)));
        float remainingDistance = min(last - cursor, max(0.0, summedExtent - traversed));
        // The intervals overlap heavily for a tall cloud bank. The
        // remaining length cannot exceed the distance to the last exit.
        float coverageStep = min(remainingDistance,last-cursor) / float(maxSteps - integrated);
        float distanceStep = mix(6.5, 190.0, smoothstep(250.0, 42000.0, cursor));
        // Preserve short integration intervals around the camera. Farther
        // out, use the ray cone as well: longitudinal samples substantially
        // smaller than the pixel footprint only repeat filtered density.
        float coneStep = min(190.0, 3.3 * angularFootprint * cursor);
        distanceStep = max(distanceStep, mix(6.5, coneStep, smoothstep(400.0, 1900.0, cursor)));
#ifdef NATIVE_CLOUD_READ_TRANSPORT
        // In a distant chord, integrate the larger filtered interval with
        // two quadrature taps. Preserve the original march near the eye.
        distanceStep=max(distanceStep, mix(6.5,58.0,grazing*smoothstep(450.0,2600.0,cursor)));
#endif
        float step = mix(max(coverageStep, distanceStep), distanceStep, nearDetail);
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
        // A downward ray crosses a much shorter vertical density scale than
        // a horizontal one. Preserve the width of a resolved turret at its
        // illuminated surface before consuming the remaining step budget.
        float pixelM=angularFootprint*cursor;
        float crownWeight=topView*(1.0-smoothstep(52.0,125.0,pixelM));
        step=mix(step,max(coverageStep,min(step,max(28.0,1.65*pixelM))),crownWeight);
        // Reserve samples for the first few optical depths. The tail
        // smoothly recovers the coverage budget behind the first skin.
        float entry=smoothstep(.24,.85,result.transmittance)*
                    (1.-smoothstep(.33,.74,float(integrated)/float(maxSteps)))*
                    (1.-smoothstep(11.,32.,pixelM));
        step=mix(step,min(step,max(15.,2.4*pixelM)),entry);
#endif
#ifdef NATIVE_CLOUD_READ_TRANSPORT
        // The remaining signal is bounded by transmittance. Integrate the
        // attenuated interior on longer intervals; the entry, thin wisps
        // and a clear line of sight retain the original quadrature.
        // Grow the interval only after two dense, similar observations
        // in the same active set. Keep the entry and every gap resolved.
        step*=1.+stableBody*1.35;
        step*=1.0+1.25*(1.0-smoothstep(.12,.83,result.transmittance))+
            1.35*(1.0-smoothstep(.02,.38,result.transmittance));
#endif
        float end = min(boundary, cursor + step);
        float extent = end - cursor;
        uvec2 densityObjects=segmentObjects;
#ifdef NATIVE_CLOUD_READ_TRANSPORT
        if(cursor>=cellEnd)
            occupiedObjects=nativeCloudCellMask(rayOrigin,direction,cursor,boundary,segmentObjects,cellEnd);
        // The occupancy interval is conservative for every overlapping
        // bank. Bypass all empty samples in one operation but account for
        // them in the longitudinal LOD. Otherwise a distant gap expands
        // the step budget of every bank behind it, starving adjacent lanes.
        if(cellEnd>=end && all(equal(occupiedObjects,uvec2(0)))) {
            priorSigma=stableBody=0.;
            float gap=cellEnd-cursor;
            integrated+=min(max(1,int(gap/max(.1,step))),max(1,maxSteps-integrated-1));
            traversed+=gap;
            cursor=cellEnd;
            continue;
        }
        if(end<=cellEnd) {
            densityObjects=occupiedObjects;
        }
#endif
        float footprint = max(.30 * extent, max(1e-6, angularFootprint) * end);
        float distance = .5 * (cursor + end);
        float relief = max(1.0 - smoothstep(780.0, 2250.0, distance),
            max(.87*topView,flankView)*(1.0-smoothstep(18.0,55.0,footprint)));
        int dominant;
        float density,localCondensate;
        float quadrature = (1.0 - smoothstep(29.0, 68.0, footprint)) *
                           (1.0 - smoothstep(3900.0, 8200.0, distance));
#ifdef NATIVE_CLOUD_READ_TRANSPORT
        // The narrowest vertical thread has a 13 m characteristic scale.
        // Two taps within a few metres mostly repeat the same density.
        // Across all viewing directions, collapse a tap pair once its
        // spacing falls below the smallest resolved density feature.
        quadrature*=smoothstep(4.5,14.,extent*.57735*quadrature)*(1.-stableBody);
        quadrature*=mix(1.0,smoothstep(6.5,22.0,extent),grazing);
        // A second evaluation of all banks is useful at the entry skin.
        // In the attenuated interior the eye sees only a small residual.
        quadrature*=1.-smoothstep(370.,1350.,distance)*
                         (1.-smoothstep(.24,.73,result.transmittance));
#endif
        int taps=quadrature>.10?2:1;
        float spread=taps==2?.2886751346*extent*quadrature:0.;
        float support=taps==2?max(angularFootprint*end,mix(.42,.24,quadrature)*extent):footprint;
        float sum=0.,change=0.,peak=-1.,moment=0.;
        dominant=-1;
        for(int tap=0;tap<taps;++tap) {
            float delta=tap==0?-spread:spread;
            int owner;
            float condensate;
            uvec2 candidates=densityObjects;
#ifdef NATIVE_CLOUD_READ_TRANSPORT
            // A chord may cross a cell exit between its two taps. The
            // conservative mask is still valid up to that exit only.
            if(distance+delta<cellEnd)candidates=occupiedObjects;
#endif
            float sampled=nativeCloudSampleRay(rayOrigin+direction*(distance+delta),support,
                NATIVE_CLOUD_ARRAY_ARGUMENT candidates,owner,relief,regime,condensate);
            if(sampled>peak) {dominant=owner;peak=sampled;}
            sum+=sampled;
            moment+=delta*sampled;
            change+=condensate;
        }
        density=sum/float(taps);
        localCondensate=change/float(taps);
        distance+=moment/max(sum,1.e-12);
        cursor = end;
        traversed += extent;
        ++integrated;
        float extinction = nativeCloudExtinction(density);
        float stepDepth = extinction * extent;
#ifdef NATIVE_CLOUD_READ_TRANSPORT
        float residual=abs(extinction-priorSigma)/max(.0001,max(extinction,priorSigma));
        stableBody=(1.-smoothstep(.08,.36,residual))*smoothstep(.002,.009,extinction)*
            (1.-smoothstep(.18,.68,result.transmittance));
        priorSigma=extinction;
#endif
        if (stepDepth <= 1e-5)
            continue;

        NativeCloudObject cloud = NATIVE_CLOUD_OBJECT(dominant);
        float iceFraction=nativeCloudIceWeight(cloud);
        if(hasSunlight&&needIceHalo&&iceFraction>0.0) {
            iceHalo=nativeCloudIceHalo(cosine,angularFootprint);
            needIceHalo=false;
        }
        if(hasSunlight&&cosine>=.972&&coronaCloud!=dominant) {
            waterCorona=nativeCloudWaterCorona(cosine,angularFootprint,cloudPrecipitation.x,cloud);
            coronaCloud=dominant;
        }
        // Multiple-scattered radiance varies more slowly than extinction.
        // Share the optical-depth endpoints across nearby integration
        // samples and interpolate in cloud-relative metres. Density and
        // opacity still use both of the close-range taps above.
        float localInside=inside*(1.0-smoothstep(520.0,1950.0,distance));
        float stepTransmittance = exp(-stepDepth);
        float contribution = result.transmittance * (1.0 - stepTransmittance);
        vec2 light=vec2(0);
        float share=0.0;
#ifdef NATIVE_CLOUD_READ_TRANSPORT
        vec3 pathDepth; vec4 diffuseField,incidentMoment;
        share=nativeCloudCachedDepth(cloud,dominant,rayOrigin+direction*distance,footprint,contribution,grazing,pathDepth,diffuseField,incidentMoment);
        if(share>0.0)light=nativeCloudLightFromDepth(pathDepth,sunlight,hasSunlight,localInside);
#endif
        if(share<1.0) {
            float lightOrigin = dot(cloud.centerExtinction.xyz - rayOrigin, direction);
            float lightCoordinate = (distance - lightOrigin) / lightStride;
            float cell = floor(lightCoordinate);
            if (illuminatedCloud != dominant || lightCell != cell) {
                vec3 samplePoint = rayOrigin + direction * (lightOrigin + cell * lightStride);
                bool changedCloud = illuminatedCloud != dominant;
                if (changedCloud) {
                    blockers = hasSunlight?nativeCloudLightBlockers(NATIVE_CLOUD_ARRAY_ARGUMENT dominant, objectCount, sunlight):ivec2(-1);
                    illuminatedCloud = dominant;
                }
                lightLow = !changedCloud && cell == lightCell + 1.0 ? lightHigh :
                    nativeCloudLightSample(NATIVE_CLOUD_ARRAY_ARGUMENT cloud, blockers, samplePoint, sunlight, hasSunlight,
                        lightFootprint, localInside, regime);
                lightHigh = nativeCloudLightSample(NATIVE_CLOUD_ARRAY_ARGUMENT cloud, blockers,
                    samplePoint + direction * lightStride, sunlight, hasSunlight, lightFootprint, localInside, regime);
                lightCell = cell;
            }
            light=mix(mix(lightLow,lightHigh,fract(lightCoordinate)),light,share);
        }
        // The transport lattice and exact secondary probes both integrate
        // the coarse volume (relief=0). Add only the condensate difference
        // in the receiver's correlated near field. Clamp the chord in thin
        // objects and the optical correction so a wisp cannot black out.
        float chord=min(78.0,.24*min(cloud.radiiSeed.y,min(cloud.radiiSeed.x,cloud.radiiSeed.z)));
        // Dense pockets attenuate the local direct beam more than diffuse
        // skylight. The signed correction also lets a gap remain backlit.
        float pocket=clamp(nativeCloudExtinction(localCondensate)*chord,-.32,.32);
        float receiverDepth=pocket*(1.0+.30*smoothstep(.005,.026,extinction));
        light=max(vec2(0),light+vec2(1.0,.72)*receiverDepth);
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
        // Tiny residual samples in an opaque chord already have cached
        // lighting. Fade out the short-range receiver probe there only.
        vec4 escape=vec4(0,0,0,1);
        float probeWeight=1.;
#ifdef NATIVE_CLOUD_READ_TRANSPORT
        if(share>.99) {
            // Distant probes below one footprint contribute no resolved
            // structure. Fade to the prefiltered moment for broad chords.
            probeWeight=smoothstep(.012,.11,result.transmittance)*
                (1.-smoothstep(22.,56.,footprint));
        }
#endif
        if(probeWeight>0.) {
            vec2 nearLight=light;
            vec4 nearEscape=nativeCloudNeighbourhood(cloud,rayOrigin+direction*distance,extinction,
                                                footprint,sunlight,regime,nearLight);
            escape=mix(escape,nearEscape,probeWeight);
            light=mix(light,nearLight,probeWeight);
        }
#endif
        // Local scattering uses a fixed neighbourhood length. Changing the
        // numerical march spacing therefore leaves the light mixture stable.
        vec3 singleScatter;
#if defined(NATIVE_VOXEL_ATMOSPHERE_GLSL) && defined(NATIVE_CLOUD_GLOBAL_BUFFER)
        // An illuminated turret and a sheltered base can share the same
        // object. Evaluate sky entry at the optical sample, not its owner.
        // A change of dominant cloud in overlaps must not change the sky.
        receiverSky=nativeSkyIrradianceAt(nativeCloudWorldPoint(rayOrigin+direction*distance));
#endif
        vec3 source = nativeCloudSourceComponents(light.x, light.y, extinction * 35.0,
                                        phase, sunRadiance, receiverSky, groundRadiance, cloud.windTime.y,
                                        inside * (1.0 - smoothstep(520.0, 1950.0, distance)), cloudPrecipitation,
                                        waterCorona,iceHalo,iceFraction,singleScatter);
#ifdef NATIVE_CLOUD_GLOBAL_BUFFER
        vec3 multiple=max(vec3(0),source-singleScatter);
#ifdef NATIVE_CLOUD_READ_TRANSPORT
        if(diffuseField.x>=0.) {
            // The cached field replaces a portion of the analytic higher
            // orders. It cannot add a second sun or attenuate opacity.
            float shelter=1.-exp(-.54*light.x-.32*light.y);
            float participation=(1.-iceFraction)*smoothstep(.03,.52,extinction*90.)*
                smoothstep(.08,.56,shelter)*(1.-.66*cloud.windTime.y);
            // Reconstruct the short path lost to spatial filtering from the
            // difference between local extinction and the cell mean. This
            // keeps a clear channel bright without reintroducing a direct beam.
            float lengthM=clamp(.14*cloud.radiiSeed.y,12.,76.);
            float residual=clamp((extinction-diffuseField.w)*lengthM,-.56,.84);
            float escapeSun=exp(-.32*light.x);
            float escapeSky=exp(-.41*light.y);
            // Resolve cloud-scale flux and a subcell escape path separately.
            // A roof opening can light a neighbouring cell even if the
            // solar beam at this point is occluded by another cloud.
            float openSky=mix(diffuseField.y,escapeSky,.30);
            float lateral=max(0.,diffuseField.x-escapeSun);
            float trapped=clamp(1.-max(openSky,diffuseField.x),0.,1.);
            vec3 indirect=sunRadiance*((.129*diffuseField.x+.032*diffuseField.z)*
                            mix(.52,1.15,escapeSun)+.037*lateral)
                         +receiverSky*(.022+.71*openSky)
                         +groundRadiance*(.055+.103*(1.-openSky))*(1.-.32*trapped);
            // The coarse field carries both hemispheres. Use the signed
            // moment only for the higher orders, not for direct highlights.
            // A dark cavity has little return even for an open local lobe.
            float diffuseMean=dot(diffuseField.xyz,vec3(.53,.35,.12));
            float exchange=clamp((incidentMoment.w-diffuseMean)/(.09+diffuseMean),-.65,.65);
            float incoming=dot(incidentMoment.xyz,direction);
            float channel=dot(incidentMoment.xyz,escape.xyz);
            float anisotropy=clamp(1.+.75*incoming+.54*channel,.53,1.51);
            indirect*=mix(1.,anisotropy,shelter)*(1.+.46*exchange*shelter);
            indirect*=exp(-residual*mix(.52,.89,localInside));
            multiple=mix(multiple,indirect,participation*mix(.74,.89,localInside));
        }
#endif
        source=singleScatter+nativeCloudDiffuseTransport(multiple,receiverSky,groundRadiance,direction,
            sunlight,light,escape,localInside,1.-iceFraction);
#endif
        uint sampleCloud = uint(dominant);
        if (result.dominantCloud == sampleCloud)
            ownershipMargin += contribution;
        else if (contribution > ownershipMargin) {
            result.dominantCloud = sampleCloud;
            ownershipMargin = contribution - ownershipMargin;
        } else ownershipMargin -= contribution;
        result.radiance += contribution * source;
        result.weightedDistance += contribution * distance;
        result.transmittance *= stepTransmittance;
    }
    result.dominantConfidence = clamp(ownershipMargin / max(1.e-6, 1.0 - result.transmittance), 0.0, 1.0);
    // No last-hit normal or per-owner tint. All radiance, including
    // the crown, was integrated before combining overlapping layers.
    return result;
}

NativeCloudVolume nativeMarchClouds(vec3 rayOrigin, vec3 rayDirection, float pathEnd,
                                  float simulationTime, uint objectCount,
                                  NATIVE_CLOUD_ARRAY_PARAMETER
                                  vec3 sunDir, vec3 sunRadiance, vec3 skyRadiance, vec3 groundRadiance,
                                  float angularFootprint)
{
    return nativeMarchClouds(rayOrigin, rayDirection, pathEnd, simulationTime, objectCount, NATIVE_CLOUD_ARRAY_ARGUMENT
                             sunDir, sunRadiance, skyRadiance, groundRadiance, angularFootprint,
                             nativeCloudMask(objectCount));
}

NativeCloudVolume nativeMarchClouds(vec3 rayOrigin, vec3 rayDirection, float pathEnd,
                                  float simulationTime, uint objectCount,
                                  NATIVE_CLOUD_ARRAY_PARAMETER
                                  vec3 sunDir, vec3 sunRadiance, vec3 skyRadiance, vec3 groundRadiance,
                                  uvec2 activeObjects)
{
    return nativeMarchClouds(rayOrigin, rayDirection, pathEnd, simulationTime, objectCount, NATIVE_CLOUD_ARRAY_ARGUMENT
                             sunDir, sunRadiance, skyRadiance, groundRadiance, .0010, activeObjects);
}

NativeCloudVolume nativeMarchClouds(vec3 rayOrigin, vec3 rayDirection, float pathEnd,
                                  float simulationTime, uint objectCount,
                                  NATIVE_CLOUD_ARRAY_PARAMETER
                                  vec3 sunDir, vec3 sunRadiance, vec3 skyRadiance, vec3 groundRadiance)
{
    return nativeMarchClouds(rayOrigin, rayDirection, pathEnd, simulationTime, objectCount, NATIVE_CLOUD_ARRAY_ARGUMENT
                             sunDir, sunRadiance, skyRadiance, groundRadiance, .0010,
                             nativeCloudMask(objectCount));
}

#undef NATIVE_CLOUD_OBJECT
#undef NATIVE_CLOUD_ARRAY_ARGUMENT
#undef NATIVE_CLOUD_ARRAY_PARAMETER

#endif
