#ifdef NATIVE_EARTH_IMAGES
#extension GL_EXT_nonuniform_qualifier : require
#endif
#include "native_voxel.glsl"
layout(constant_id=0) const uint nativeSurfaceMode=0u;
#if !defined(NATIVE_MASK_OWNER) && !defined(NATIVE_VOXEL_TRANSPARENT)
layout(early_fragment_tests) in;
#endif
#ifdef NATIVE_VOXEL_TRANSPARENT
#include "scene_depth_trace.glsl"
layout(set=2,binding=0) uniform sampler2D opaqueColor;
layout(set=2,binding=1) uniform sampler2D opaqueDepth;
#endif

#ifdef NATIVE_EARTH_IMAGES
layout(set=1,binding=0) uniform sampler2D earthImages[NATIVE_EARTH_IMAGES];
layout(set=1,binding=1) uniform sampler2D normalPages[NATIVE_EARTH_IMAGES];
layout(set=1,binding=2) uniform sampler2D surfacePages[NATIVE_EARTH_IMAGES];
layout(set=1,binding=3) uniform sampler2D emissivePages[NATIVE_EARTH_IMAGES];
// Non-uniform indexing is required even with a flat instance varying:
// a single subgroup can shade multiple draw commands.
#define nativeMaterialLane nonuniformEXT(voxelFrame.draws[drawIndex].flags.w>>16u)
#define nativeNormalMap normalPages[nativeMaterialLane]
#define surfaceMap surfacePages[nativeMaterialLane]
#define emissiveMap emissivePages[nativeMaterialLane]
#else
layout(set=1,binding=0) uniform sampler2D baseColorMap;
layout(set=1,binding=1) uniform sampler2D nativeNormalMap;
layout(set=1,binding=2) uniform sampler2D surfaceMap;
layout(set=1,binding=3) uniform sampler2D emissiveMap;
#endif
layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec2 texcoord;
layout(location=3) in vec4 previousClip;
layout(location=4) flat in uint drawIndex;
layout(location=5) in vec3 canopyLight;
#ifdef NATIVE_MASK_OWNER
#ifdef NATIVE_PRIMITIVE_OWNER
layout(location=0) out uvec2 owner;
#else
layout(location=0) out uint owner;
#endif
vec4 linearColor,motion;
uint objectId;
#else
#ifndef NATIVE_VOXEL_TRANSPARENT
layout(input_attachment_index=0,set=0,binding=9) uniform usubpassInput visibleOwner;
#endif
layout(location=0) out vec4 linearColor;
#ifndef NATIVE_VOXEL_TRANSPARENT
layout(location=1) out uint objectId;
layout(location=2) out vec4 motion;
#endif
#endif
#ifdef NATIVE_HYBRID_LIGHTING
layout(location=3) out vec4 lightsNormal;
layout(location=4) out vec4 lightsDiffuseResponse;
layout(location=5) out vec4 lightsIndirectFallback;
layout(location=6) out vec4 lightsSpecularFallback;
layout(location=7) out uvec4 lightsSolar;
#endif

const float pi=3.14159265358979323846;

#define NATIVE_SURFACE_SKY
#include "native_voxel_atmosphere.glsl"
#include "native_voxel_cloud_lighting.glsl"
#include "native_voxel_shadow_pages.glsl"
#include "native_voxel_survey_detail.glsl"
#include "native_voxel_ground_material.glsl"
#include "native_voxel_facade.glsl"
#include "native_voxel_leaf.glsl"
#include "native_voxel_canopy.glsl"
#include "native_voxel_reflectance.glsl"
#include "native_voxel_deferred.glsl"

vec3 materialNormal(vec3 geometricNormal,vec3 sampleNormal,out float meanLength) {
    meanLength=1.0;
    vec3 dx=dFdx(worldPosition),dy=dFdy(worldPosition);
    vec2 ux=dFdx(texcoord),uy=dFdy(texcoord);
    if(all(lessThanEqual(abs(sampleNormal.xy-vec2(.5)),vec2(.002)))&&sampleNormal.z>.999)
        return geometricNormal;
    float determinant=ux.x*uy.y-ux.y*uy.x;
    if(abs(determinant)<1.e-12)return geometricNormal;
    vec3 tangent=(dx*uy.y-dy*ux.y)/determinant;
    vec3 bitangent=(dy*ux.x-dx*uy.x)/determinant;
    tangent-=geometricNormal*dot(geometricNormal,tangent);
    if(dot(tangent,tangent)<1.e-16)return geometricNormal;
    tangent=normalize(tangent);
    float signB=dot(cross(geometricNormal,tangent),bitangent)<0.0 ? -1.0 : 1.0;
    bitangent=cross(geometricNormal,tangent)*signB;
    vec3 encoded=sampleNormal*2.0-1.0;
    meanLength=min(1.0,length(encoded));
    return nativeUnit(mat3(tangent,bitangent,geometricNormal)*encoded,geometricNormal);
}

// The CPU publishes radiance at the regional mean. Reweight the separate
// unit responses with local cloud and sky illumination. Local lamps and
// emissive surfaces are invariant. Interpolate after decoding RGB10.
vec3 nativeTransfer(uint v) {
    vec3 root=vec3((uvec3(v)>>uvec3(0,10,20))&1023u)*(2./1023.);
    return root*root;
}

vec3 nativeRelight(uvec4 t,bool mirror,vec3 solarDelta,vec3 skyDelta) {
    uvec2 pair=mirror?t.zw:t.xy;
    return nativeTransfer(pair.x)*solarDelta+nativeTransfer(pair.y)*skyDelta;
}

vec4 sampleLobes(vec4 lobes[6],vec3 unitDirection) {
    vec3 weight=unitDirection*unitDirection;
    return weight.x*lobes[unitDirection.x>=0.0 ? 0 : 1]+
           weight.y*lobes[unitDirection.y>=0.0 ? 2 : 3]+
           weight.z*lobes[unitDirection.z>=0.0 ? 4 : 5];
}

vec4 turfFibre(vec2 point,vec2 dx,vec2 dy,out vec2 gradient) {
    const mat2 basis=mat2(.74,.67,-.67,.74);
    const mat2 alternate=mat2(.94,-.35,.35,.94);
    vec2 chart=basis*point;
    vec4 primary=textureGrad(emissiveMap,fract(chart*.50),basis*dx*.50,basis*dy*.50);
    // Blend two rotated samples of the same leaf material through a stable
    // world field. The two projections hide tiling without extra instances.
    float blend=smoothstep(.20,.80,nativeGroundNoise(chart*.64).x);
    vec4 fibre=primary;
    gradient=transpose(basis)*(primary.gb-.5);
    if(blend>.02) {
        vec4 secondary=textureGrad(emissiveMap,fract(alternate*point*.73+vec2(.31,.72)),
            alternate*dx*.73,alternate*dy*.73);
        fibre=mix(primary,secondary,blend);
        gradient=mix(gradient,transpose(alternate)*(secondary.gb-.5),blend);
    }
    return fibre;
}

#ifdef NATIVE_VOXEL_TRANSPARENT
vec3 glassBackground(NativeVoxelDraw material,vec3 face,vec3 viewDirection,out vec3 attenuation) {
    attenuation=vec3(1);
    const float ior=1.5;
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    vec3 background=texelFetch(opaqueColor,pixel,0).rgb;
    if(material.glass.w<=0.0)return background;

    vec3 inside=refract(-viewDirection,face,1.0/ior);
    float path=material.glass.w/max(-dot(inside,face),1.e-4);
    if(material.glassOptics.x>0.0)attenuation=pow(clamp(material.glass.rgb,vec3(1.e-6),vec3(1)),vec3(path/material.glassOptics.x));
    // The front interface is already included in throughWeight. The
    // second interface and internal returns form a geometric series.
    float cosAir=clamp(dot(face,viewDirection),0.,1.);
    float cosGlass=clamp(-dot(inside,face),0.,1.);
    float rs=(cosAir-ior*cosGlass)/max(.0001,cosAir+ior*cosGlass);
    float rp=(ior*cosAir-cosGlass)/max(.0001,ior*cosAir+cosGlass);
    float back=clamp(.5*(rs*rs+rp*rp),0.,1.);
    attenuation*=(1.-back)/max(vec3(.0001),1.-back*back*attenuation*attenuation);
    vec3 exitPosition=worldPosition+inside*path;
    vec3 outside=refract(inside,face,ior);
    DepthTraceHit hit=traceSceneDepth(opaqueDepth,opaqueDepth,voxelFrame.cameraClip*vec4(exitPosition,1),
        voxelFrame.cameraClip*vec4(outside,0),32,0.0,false);
    return hit.found?texelFetch(opaqueColor,hit.pixel,0).rgb:background;
}
#endif

void main() {
#ifdef NATIVE_HYBRID_LIGHTING
    lightsNormal=vec4(0);
    lightsDiffuseResponse=vec4(0);
    lightsIndirectFallback=vec4(0);
    lightsSpecularFallback=vec4(0);
    lightsSolar=uvec4(0);
#endif
#ifndef NATIVE_VOXEL_TRANSPARENT
    motion=vec4(0);
#endif

#if !defined(NATIVE_MASK_OWNER) && !defined(NATIVE_VOXEL_TRANSPARENT)
#ifdef NATIVE_PRIMITIVE_OWNER
    if(any(notEqual(subpassLoad(visibleOwner).rg,uvec2(drawIndex+1u,uint(gl_PrimitiveID)))))discard;
#else
    if(subpassLoad(visibleOwner).r!=drawIndex+1u)discard;
#endif
#endif
    NativeVoxelDraw material=voxelFrame.draws[drawIndex];
    bool terrain=(material.flags.w&1u)!=0u;
    bool wood=(material.flags.w&4096u)!=0u;
    bool stone=(material.flags.w&8192u)!=0u;
    bool authoredTree=wood&&material.vegetationUv.x<0.;
    float skyAccess=canopyLight.y;
    bool layered=authoredTree&&material.vegetationUv.x==-4.;
    bool filament=authoredTree&&material.vegetationUv.x==-7.;
    // Integrate the projected interval, including the triangular last
    // segment, before any alpha-test discard can invalidate derivatives.
    float bladeCoverage=1.;
    if(filament) {
        float width=max(1.e-4,1.32*fwidth(texcoord.x));
        float span=clamp((1.-canopyLight.x)*8.,0.,1.);
        bladeCoverage=clamp((min(span,texcoord.x+.5*width)-max(-span,texcoord.x-.5*width))/width,0.,1.);
    }
    bool meadow=filament||(authoredTree&&material.vegetationUv.x==-5.);
    bool needles=authoredTree&&(material.vegetationUv.x==-3.||(layered&&material.vegetationUv.z<.45));
    bool litter=wood&&material.vegetationUv.y==3.;
    bool leafSurface=wood&&!litter&&canopyLight.z>=0.;
    bool mappedWood=wood&&(material.flags.w&1024u)!=0u;
    vec4 woodData=vec4(.5,.5,.8,.77);
    bool vegetationDraw=(material.flags.w&256u)!=0u;
    bool groundBoundary=(material.flags.w&nativeGroundBoundaryFlag)!=0u;
    vec2 colorUv=texcoord;
    if(vegetationDraw) {
        vec2 atlasSize=vec2(textureSize(nativeNormalMap,0));
        colorUv=(texcoord*atlasSize-1.0)/(atlasSize-2.0);
    }
#ifdef NATIVE_EARTH_IMAGES
    vec4 base=texture(earthImages[nonuniformEXT(material.flags.w>>16u)],colorUv)*material.tint;
#else
    vec4 base;
    if(filament) {
        float age=texcoord.y;
        float dry=smoothstep(.29,.87,age+.14*smoothstep(.73,1.,canopyLight.x));
        float vein=(1.-smoothstep(.0,.29,abs(texcoord.x)))*(1.-smoothstep(.3,1.3,fwidth(texcoord.x)));
        vec3 green=mix(vec3(.065,.109,.033),vec3(.171,.207,.069),min(age*2.9,1.));
        vec3 straw=mix(vec3(.253,.176,.070),vec3(.40,.307,.159),age);
        base=vec4(mix(green,straw,dry)*(.96+.12*vein),1.);
        woodData=vec4(.5,.5,.72+.2*dry,.73-.46*dry);
    } else if(mappedWood&&authoredTree){
        // Preserve the source alpha on both sides of a bent leaf. Bias only
        // the lamina textures, so distant bark retains ordinary mip filtering.
        float bias=leafSurface?nativeLeafMipBias(material.vegetationUv.x):0.;
        vec2 coord=leafSurface?texcoord:fract(texcoord);
        vec2 dx=dFdx(texcoord)*exp2(bias),dy=dFdy(texcoord)*exp2(bias);
        base=textureGrad(baseColorMap,coord,dx,dy)*material.tint;
        woodData=textureGrad(surfaceMap,coord,dx,dy);
    } else if(mappedWood){
        float chart=leafSurface?material.vegetationUv.y:material.vegetationUv.x;
        if(litter)chart=canopyLight.z<.5?3.:canopyLight.z<1.5?5.:canopyLight.z<2.5?0.:4.;
        vec2 tile=vec2(mod(chart,3.),floor(chart/3.));
        vec2 coord=leafSurface?clamp(texcoord,0.,1.):fract(texcoord);
        vec2 atlas=(tile*544.+16.+512.*coord)/vec2(1632,1088);
        // Differentiate unwrapped UVs to avoid a blurry seam on the trunk.
        vec2 dx=dFdx(texcoord)*512.,dy=dFdy(texcoord)*512.;
        dx*=min(1.,24./max(.001,length(dx)));
        dy*=min(1.,24./max(.001,length(dy)));
        dx/=vec2(1632,1088);dy/=vec2(1632,1088);
        base=textureGrad(baseColorMap,atlas,dx,dy)*material.tint;
        woodData=textureGrad(surfaceMap,atlas,dx,dy);
    } else base=texture(baseColorMap,colorUv)*material.tint;
#endif
    vec3 viewDirection=nativeUnit(voxelFrame.eye.xyz-worldPosition,vec3(0,1,0));
    vec3 geometricNormal=nativeUnit(worldNormal,vec3(0,1,0));
    // Survey albedo stays on the wall chart. A different, metric chart
    // tiles the linear detail maps so every wall has the same texel size.
    bool plaster=material.glassOptics.w==1.&&material.flags.z!=0u;
    vec3 wallAxis=nativeUnit(cross(vec3(0,1,0),geometricNormal),vec3(1,0,0));
    vec2 wallUv=vec2(dot(worldPosition,wallAxis),worldPosition.y)*.4;
    vec2 wallDx=dFdx(wallUv),wallDy=dFdy(wallUv);
    vec4 normalAndSpecular=material.flags.z==0u?vec4(.5,.5,1,1):
        plaster?textureGrad(nativeNormalMap,fract(wallUv),wallDx,wallDy):texture(nativeNormalMap,texcoord);
    float meanNormalLength;
    vec3 normal=geometricNormal;
    meanNormalLength=1.;
    if(mappedWood&&!layered){
        vec2 bump=(woodData.xy*2.-1.)*(leafSurface?.53:.89);
        vec3 local=vec3(bump,sqrt(max(.001,1.-dot(bump,bump))));
        normal=materialNormal(geometricNormal,local*.5+.5,meanNormalLength);
    } else if(plaster) {
        vec3 micro=normalAndSpecular.rgb*2.-1.;
        meanNormalLength=min(1.,length(micro));
        vec3 wallUp=cross(geometricNormal,wallAxis);
        normal=nativeUnit(geometricNormal+.74*(wallAxis*micro.x+wallUp*micro.y),geometricNormal);
        normalAndSpecular.a=.68;
    } else if(material.flags.z!=0u)normal=materialNormal(geometricNormal,normalAndSpecular.rgb,meanNormalLength);
    vec2 facadeDx=dFdx(colorUv),facadeDy=dFdy(colorUv);
    vec3 normalDx=dFdx(normal),normalDy=dFdy(normal);
    vec3 positionDx=dFdx(worldPosition),positionDy=dFdy(worldPosition);
    uint terrainProfile=(material.flags.w>>1u)&127u;
    bool vegetationCanopy=vegetationDraw&&canopyLight.x<0.0;
    bool spray=vegetationDraw&&!vegetationCanopy&&canopyLight.z<0.;
    bool grassCrown=vegetationCanopy&&canopyLight.x<-1.5;
    bool grassSheet=meadow||grassCrown||(vegetationDraw&&!vegetationCanopy&&!spray);
    bool shrubSheet=spray||(vegetationCanopy&&!grassCrown);
    float canopyLevel=clamp(canopyLight.x,0.,1.);
    float canopyCover=1.;
    float canopyHeight=grassSheet?.15:.96;
    vec2 canopyRoot=worldPosition.xz;
    float pixelM=max(length(positionDx),length(positionDy));
#if !defined(NATIVE_MASK_OWNER) && !defined(NATIVE_VOXEL_TRANSPARENT)
    if(terrain&&pixelM<.32&&!vegetationDraw) {
        // Retain the anisotropic footprint on oblique ortho charts. Use
        // the next octave only to estimate a bounded luminance detail band.
        // Do not sharpen across a tile border or extrapolate beyond mip 0.
#ifdef NATIVE_EARTH_IMAGES
        #define surveyChart earthImages[nonuniformEXT(material.flags.w>>16u)]
#else
        #define surveyChart baseColorMap
#endif
        vec2 dims=vec2(textureSize(surveyChart,0));
        vec2 span=abs(facadeDx)+abs(facadeDy)+1./dims;
        vec2 border=min(colorUv,1.-colorUv)/span;
        float fade=smoothstep(1.,3.,min(border.x,border.y))*(1.-smoothstep(.12,.32,pixelM));
        if(fade>0.) {
            vec3 low=textureGrad(surveyChart,colorUv,facadeDx*2.,facadeDy*2.).rgb*material.tint.rgb;
            vec3 y=vec3(.2126,.7152,.0722);
            float gain=dot(base.rgb-low,y)/max(.06,dot(base.rgb,y));
            base.rgb*=1.+fade*clamp(.31*gain,-.095,.095);
        }
        #undef surveyChart
    }
#endif
    // Capture area coverage before unpremultiplying the atlas. Opaque
    // depth and IDs still follow the authored cutout.
    bool crownEdge=authoredTree&&leafSurface&&!meadow;
    float leafArea=clamp(base.a,0.,1.);
    if(layered) {
        // A far slice is a filtered slab with gaps. Integrate over the
        // pixel footprint before testing coverage, including on the mask pass.
        float pitch=distance(worldPosition,voxelFrame.eye.xyz)*voxelFrame.metrics.y;
        leafArea=nativeCrownCoverage(leafArea,pitch,material);
    }
    float transition=clamp(.52*fwidth(base.a),.085,.43);
    float leafCoverage=mix(leafArea,smoothstep(material.surface.w-transition,
        material.surface.w+transition,leafArea),.30);
#ifndef NATIVE_VOXEL_EARLY_OPAQUE
    if(vegetationCanopy) {
        vec4 canopy=texture(nativeNormalMap,texcoord);
        bool turf=grassCrown;
        canopyLevel=canopyLight.z;
        canopyCover=canopy.b*canopyLight.y;
        canopyHeight=5.*canopy.a;
        canopyRoot=material.pose[3].xz+(texcoord-material.vegetationUv.xy)
            /material.vegetationUv.zw*vec2(material.pose[0].x,material.pose[2].z);
        // A primitive token certifies this exact cutout, including holes
        // between canopy layers. A draw-only token cannot distinguish them.
#if defined(NATIVE_MASK_OWNER) || !defined(NATIVE_PRIMITIVE_OWNER)
        bool verified=turf?canopy.b>.52&&canopy.a<.135:canopy.b>.27&&canopy.a>.146;
        if(groundBoundary) {
            vec3 clearance=nativeGroundClearance(textureLod(surfaceMap,texcoord,0.0).rgb);
            verified=verified&&min(clearance.x,clearance.y)>(turf?.11:.25);
        }
        if(!verified||canopyLight.y<.025)discard;
        // The basal layer is continuous. Upper surfaces open onto the
        // layers below. At subpixel scales transfer coverage to the base.
        float distanceM=distance(worldPosition,voxelFrame.eye.xyz);
        // Grazing derivatives vary abruptly between adjacent triangles.
        // Keep pore topology anchored to the chart across these edges.
        float projected=distanceM*voxelFrame.metrics.y;
        float nearStems=1.-smoothstep(2.,13.,distanceM);
        float threshold=turf?(canopyLevel>.75?.68:.45)+.22*nearStems:.54;
        float layerWeight=1.-smoothstep(.058,.19,projected/(turf?1.:2.));
        float density=nativeClumpDensity(canopyRoot,canopyLevel,projected,!turf);
        bool upper=canopyLevel>(turf?.35:.72);
        if(upper&&density*layerWeight*canopyLight.y<threshold)discard;
#endif
        // Use the height-dependent light response instead of repeated
        // copies of a single surface colour.
        base.rgb*=mix(vec3(.92,.89,.78),vec3(1.16,1.19,1.02),canopyLevel);
        vec3 crown=nativeUnit(cross(positionDx,positionDy),vec3(0,1,0));
        if(crown.y<0.0)crown=-crown;
        if(turf) {
            // At grazing angles the major axis alone erases all lateral
            // variation. Limit anisotropy while retaining transverse detail.
            float axis=max(length(positionDx.xz),length(positionDy.xz));
            float area=abs(positionDx.x*positionDy.z-positionDx.z*positionDy.x);
            float footprint=max(.45*axis,sqrt(area));
            vec3 mat=nativeTurfCanopy(worldPosition.xz,crown,viewDirection,voxelFrame.sunDirection.xyz,footprint);
            vec2 topGrain;
            // Sample the rooted chart, not displaced world space. A short
            // height correction reveals the front fibres at grazing angles.
            vec2 rooted=canopyRoot;
            vec3 wave=nativeMeadowWave(rooted,footprint);
            mat.yz+=wave.yz;
            vec4 fibre=turfFibre(rooted,positionDx.xz,positionDy.xz,topGrain);
            float resolved=1.-smoothstep(.008,.047,footprint);
            if(resolved>.01) {
                vec2 parallax=viewDirection.xz/max(.32,dot(viewDirection,crown));
                vec2 offset=(fibre.a-.5)*.026*resolved*parallax;
                fibre=turfFibre(rooted+offset,positionDx.xz,positionDy.xz,topGrain);
            }
            vec3 grain=vec3(topGrain.x,0.,topGrain.y);
            float sideWeight=.80*smoothstep(.27,.75,length(crown.xz));
            if(sideWeight>.002) {
                // Near-level ground keeps the original top projection. A
                // hillside blends in projections facing its real aspect,
                // so leaf width and spacing do not stretch up the grade.
                vec2 weights=abs(crown.xz);
                weights*=weights;
                weights=sideWeight*weights/max(.001,weights.x+weights.y);
                fibre*=1.0-sideWeight;
                grain*=1.0-sideWeight;
                vec2 sideGrain;
                if(weights.x>.002) {
                    fibre+=weights.x*turfFibre(worldPosition.zy,positionDx.zy,positionDy.zy,sideGrain);
                    grain+=weights.x*vec3(0.,sideGrain.y,sideGrain.x);
                }
                if(weights.y>.002) {
                    fibre+=weights.y*turfFibre(worldPosition.xy,positionDx.xy,positionDy.xy,sideGrain);
                    grain+=weights.y*vec3(sideGrain.x,sideGrain.y,0.);
                }
            }
            vec3 relief=vec3(-mat.y,0.,-mat.z)+1.18*grain;
            normal=nativeUnit(crown+.83*(relief-crown*dot(crown,relief)),crown);
            // Microstructure changes leaf-to-leaf contrast while the terrain
            // image still drives the colour at the scale of the whole field.
            float rootMat=(1.-smoothstep(.008,.064,footprint))*canopyLight.y;
            base.rgb=mix(base.rgb,nativeGrassRoot,rootMat*clamp(.56-.6*(fibre.r-.65),.3,.75));
            base.rgb*=1.0+clamp(.43*mat.x+wave.x+1.19*(fibre.r-.65)+.26*(fibre.a-.45),-.43,.46)*canopyLight.y;
        } else {
            float footprint=max(length(positionDx),length(positionDy));
            vec2 shrubChart=worldPosition.xz+vec2(.58,-.72)*worldPosition.y;
            vec3 clump=nativeGroundDetail(shrubChart,.28,footprint);
            vec3 leaf=nativeGroundDetail(shrubChart,.074,footprint);
            vec2 grain=.31*leaf.yz+.18*clump.yz;
            normal=nativeUnit(mix(crown,vec3(-grain.x,1.,-grain.y),.63),vec3(0,1,0));
            float lightness=dot(base.rgb,vec3(.22,.71,.07));
            base.rgb=mix(base.rgb,vec3(.77,1.07,.52)*lightness,.49);
            base.rgb*=.87+.34*clump.x+.54*leaf.x;
        }
    }
#endif
    if(vegetationDraw) {
        if(!vegetationCanopy) {
            float tip=smoothstep(.02,.94,canopyLight.x);
            vec3 pigment=mix(vec3(.79,.88,.72),vec3(1.24,1.26,1.02),tip);
            base.rgb*=pigment*mix(.88,1.14,canopyLight.y);
        }
        normalAndSpecular.a=.48;
    }
    // A canopy cap represents the top of a continuous grass mat. At a
    // grazing angle the fine relief can face away from the eye without
    // becoming an underside. Preserve the eye-facing convention elsewhere.
    if(!vegetationDraw&&dot(normal,viewDirection)<0.0)normal=-normal;
    // The unbound ORM/emission defaults are exactly white and black.
    // Skip null map reads, including lanes in a partially textured batch.
    bool hasOrm=(material.flags.w&1024u)!=0u;
    bool hasEmission=(material.flags.w&2048u)!=0u;
    vec4 packedSurface=vegetationDraw||wood||!hasOrm?vec4(1.0):
        plaster?textureGrad(surfaceMap,fract(wallUv),wallDx,wallDy):texture(surfaceMap,texcoord);
    vec3 surface=packedSurface.rgb*material.surface.xyz;
    vec3 radianceEmissive=vegetationDraw||litter||terrainProfile==5u||terrainProfile==7u||terrainProfile==9u||!hasEmission?vec3(0):texture(emissiveMap,texcoord).rgb;
    vec3 face=nativeUnit(cross(dFdx(worldPosition),dFdy(worldPosition)),geometricNormal);
    if(dot(face,viewDirection)<0.0)face=-face;
#ifdef NATIVE_VOXEL_TRANSPARENT
    float opaqueZ=texelFetch(opaqueDepth,ivec2(gl_FragCoord.xy),0).r;
    if(opaqueZ>gl_FragCoord.z+1.e-7)discard;
    // Native draw textures store inverse transmission in byte tags 1..254.
    // Alpha zero denotes conventional blending with coverage from base RGBA.
    float inverseTransmissionTag=packedSurface.a*255.0;
    float opticalTransmission=inverseTransmissionTag>.5&&inverseTransmissionTag<254.5 ?
        clamp((254.0-inverseTransmissionTag)/253.0,0.0,1.0) : 0.0;
    if(opticalTransmission>0.0&&material.glass.w>0.0&&dot(geometricNormal,viewDirection)<=0.0)discard;
#else
    const float opticalTransmission=0.0;
#endif
#ifndef NATIVE_VOXEL_EARLY_OPAQUE
#if defined(NATIVE_MASK_OWNER) || !defined(NATIVE_PRIMITIVE_OWNER)
    if(nativeCrownDiscard(material,gl_FragCoord.xy)||(layered?leafArea:base.a)<material.surface.w)discard;
#endif
#ifdef NATIVE_MASK_OWNER
#ifdef NATIVE_PRIMITIVE_OWNER
    owner=uvec2(drawIndex+1u,uint(gl_PrimitiveID));
#else
    owner=drawIndex+1u;
#endif
    return;
#endif
    if(layered) {
        woodData.zw=clamp(woodData.zw/max(base.a,.12),0.,1.);
        skyAccess=woodData.z;
        woodData.z=.72;
    }
    if(authoredTree)surface.z=0.;
    if(authoredTree){
        base.rgb/=max(base.a,.12);
        base.a=1.;
    }
#endif

    vec3 skyUp=voxelFrame.options.z!=0u?nativeAirUp(worldPosition):vec3(0,1,0);
    if(vegetationDraw) {
        // Both sides of thin blades share the upward crown irradiance.
        // Face orientation is used separately for direct transmission.
        if(!vegetationCanopy)normal+=skyUp*max(0.0,.74-dot(normal,skyUp));
        normal=nativeUnit(mix(normal,skyUp,vegetationCanopy?.15:.36),skyUp);
    }
    float laminaResponse=1.;
    if(wood) {
        if(litter) {
            if(canopyLight.z<.5) {
                // Overlapping litter fades continuously into the local
                // orthophoto. The shared metric UV avoids visible patches.
                base.rgb*=vec3(1.35,1.37,1.32);
                float ridge=clamp(length(woodData.xy*2.-1.),0.,1.);
                base.a=(.58+.28*ridge)*smoothstep(.08,.81,canopyLight.x);
                base.rgb*=mix(.91,1.12,ridge);
                if(hasEmission&&pixelM<.06) {
                    // Project the same measured duff chart onto the actual
                    // mulch footprint, even where grass coverage is zero.
                    vec4 bed=surveyLayer(worldPosition.xz,vec2(1,3),3.15,pixelM);
                    float w=1.-smoothstep(.015,.06,pixelM);
                    base.rgb*=1.+w*clamp(1.65*bed.r,-.55,.63);
                    base.a=mix(base.a,min(1.,base.a*1.25),w);
                    woodData.z=mix(woodData.z,bed.a,.65*w);
                    normal=nativeUnit(normal-w*vec3(bed.g,0.,bed.b),normal);
                }
            }
            else if(canopyLight.z<1.5)base.rgb*=vec3(1.14,.51,.26);
            else if(canopyLight.z<2.5)base.rgb*=vec3(1.26,1.09,.92);
            else base.rgb*=vec3(.48,.72,.52);
            surface=vec3(.81,clamp(woodData.z,.58,.98),0.);
            normalAndSpecular.a=.48;
        } else if(leafSurface) {
            // Two-sided chlorophyll response. Broad crown normals keep
            // the indirect lobe stable, while individual leaves transmit.
            if(authoredTree) {
                // The source chart carries the veins, twigs and leaf pigment.
                // Use thickness only for the light travelling through the blade.
                laminaResponse=material.vegetationUv.z*mix(.14,1.32,woodData.w);
                // Recover the lit area of subpixel needle bundles. The
                // green needle mask excludes cones and branch wood.
                float tissue=needles?woodData.w:smoothstep(.19,.55,woodData.w);
                vec3 gain=needles?vec3(1.23,1.72,1.17):vec3(1.18,1.26,1.12);
                base.rgb=min(vec3(.86),base.rgb*mix(vec3(1.),gain,tissue));
                if(needles&&!layered) {
                    // Subpixel needles see diffuse skylight even on their shaded side.
                    base.rgb+=vec3(.039,.064,.024)*(.4+.6*skyAccess)*tissue;
                }
                if(meadow){
                    float tip=smoothstep(.02,.9,canopyLight.x);
                    // Blend the low-frequency pigment of the sward with the blade
                    // texture, retaining dry tips and fine venation.
                    float green=smoothstep(-.04,.06,base.g-base.r);
                    vec3 pigment=mix(vec3(.178,.174,.053),vec3(.135,.205,.058),green);
                    base.rgb=filament?mix(nativeGrassRoot,base.rgb,smoothstep(.0,.38,canopyLight.x))*mix(.72,1.12,tip):
                        mix(base.rgb,pigment,.48)*mix(.55,1.26,tip);
                    surface.x*=mix(.67,1.,tip);
                } else surface.x*=mix(.64,1.,skyAccess);
                surface.y=clamp(.13+.77*woodData.z,.44,.92);
            } else {
                float tip=clamp(texcoord.y,0.,1.);
                float mature=clamp(canopyLight.z*.81+.18*tip,0.,1.);
                vec3 pigment=material.tint.rgb*mix(vec3(.032,.076,.015),vec3(.203,.35,.077),mature);
                float vein=1.-smoothstep(.009,.031+fwidth(texcoord.x),abs(texcoord.x-.5));
                vein*=1.-smoothstep(.03,.23,fwidth(texcoord.x));
                laminaResponse=material.vegetationUv.z*mix(.56,1.21,woodData.w)*(1.-vein*.38);
                float leafLuma=dot(base.rgb,vec3(.23,.68,.09));
                vec3 variation=clamp(base.rgb/max(.025,leafLuma),vec3(.65),vec3(1.35));
                base.rgb=mappedWood?pigment*mix(vec3(1.),variation,.56)
                    *clamp(.42+2.6*leafLuma,.45,1.65)*(1.+vein*.18):pigment;
                float openSky=smoothstep(.14,.61,canopyLight.y+.22*canopyLight.x);
                surface.x*=mix(.54,.98,openSky)*mix(.86,1.,tip);
                surface.y=clamp(woodData.z*.69+.16+.10*(1.-tip),.45,.9);
            }
            // View the lower lamina from below. Keeping an upward
            // normal here incorrectly consumes the transmission budget.
            if(dot(normal,viewDirection)<0.)normal=-normal;
            // The deformed face follows the wind even when the
            // rest normal stays fixed at the petiole.
            normal=nativeUnit(mix(normal,face,layered?0.:.31)+(meadow?1.08:layered?.52:.15)*skyUp,skyUp);
            normalAndSpecular.a=.48;
            if(crownEdge) {
                // Fade unresolved leaf normals into a crown lobe. Use
                // projected pixel width instead of leaf-plane derivatives,
                // which diverge on edge-on leaves even beside the camera.
                float pitch=distance(worldPosition,voxelFrame.eye.xyz)*voxelFrame.metrics.y;
                float blend=smoothstep(.013,.088,pitch)*(.76+.24*(1.-leafCoverage));
                vec3 radial=worldPosition-material.pose[3].xyz;
                radial-=skyUp*dot(radial,skyUp);
                vec3 crown=nativeUnit(nativeUnit(radial,skyUp)*.67+skyUp*(.38+.79*skyAccess),skyUp);
                if(dot(crown,viewDirection)<0.)crown-=viewDirection*dot(crown,viewDirection);
                // Blend the optical response as leaves become subpixel.
                // Slice normals cannot be used as the envelope normal.
                normal=nativeUnit(mix(normal,crown,(layered?.84:.63)*blend),normal);
                surface.y=mix(surface.y,max(.76,surface.y),blend);
                normalAndSpecular.a*=1.-.37*blend;
            }
        } else {
            if(mappedWood) {
                float collar=1.-smoothstep(.01,.12,canopyLight.x);
                base.rgb*=authoredTree?mix(vec3(1.),vec3(.61,.66,.51),collar):
                    mix(vec3(1.74,1.67,1.52),vec3(.99,1.04,.83),collar);
                // Desaturate deep fissures and preserve broad cool sky fill.
                base.rgb+=vec3(.014,.013,.01)*(.6+.4*woodData.z);
                surface.y=clamp(woodData.z,.48,.97);
                normalAndSpecular.a=.63;
            } else {
            vec2 grain=vec2(worldPosition.x+worldPosition.z,.17*worldPosition.y);
            vec3 bark=nativeGroundDetail(grain,.048,max(length(positionDx),length(positionDy)));
            base.rgb=vec3(.106,.073,.049)*(.93+.60*bark.x);
            normal=nativeUnit(normal+.17*vec3(bark.y,bark.z,bark.y),geometricNormal);
            surface.y=.94;
            }
        }
    }
    if(stone) {
        float grade=clamp(texcoord.x,0.,1.);
        float cap=smoothstep(-.12,.50,texcoord.y);
        base.rgb=mix(vec3(.146,.137,.12),vec3(.51,.504,.49),grade)*mix(.65,1.,cap);
        surface.x*=mix(.55,.99,cap);
        surface.y=.91-.16*grade;
    }
    if((material.flags.w&32768u)!=0u&&pixelM<.26) {
        // A quad derivative shares one value between two pixels. That
        // aliases thin cladding edges into broken dark lines in close-ups.
#ifdef NATIVE_EARTH_IMAGES
        #define facadeAtlas earthImages[nativeMaterialLane]
#else
        #define facadeAtlas baseColorMap
#endif
        vec3 paintDx=nativeFacadeSlope(facadeAtlas,colorUv,facadeDx,facadeDy,facadeDx)*material.tint.rgb;
        vec3 paintDy=nativeFacadeSlope(facadeAtlas,colorUv,facadeDx,facadeDy,facadeDy)*material.tint.rgb;
        #undef facadeAtlas
        nativeFacade(worldPosition,skyUp,geometricNormal,viewDirection,material.glassOptics.yz,pixelM,
            paintDx,paintDy,positionDx,positionDy,base.rgb,surface,normal,normalAndSpecular.a);
    }
    float lining=material.glassOptics.w;
    if(lining==1.||lining==3.)
        nativeReliefFinish(lining,canopyLight,worldPosition,skyUp,geometricNormal,viewDirection,
            pixelM,base.rgb,surface,normal,normalAndSpecular.a);
    float pooling=0.0;
    float groundFootprint=max(length(positionDx.xz),length(positionDy.xz));
    if(terrain&&(terrainProfile==6u||terrainProfile==7u||terrainProfile==9u)&&hasOrm) {
        pooling=nativeBiomeMaterial(worldPosition,geometricNormal,skyUp,
            max(length(positionDx),length(positionDy)),packedSurface,terrainProfile!=6u,terrainProfile==9u,base.rgb,surface,normal,meanNormalLength);
    } else if(terrain&&terrainProfile==8u) {
        // A nadir ortho cannot describe the side of a cliff. Preserve its
        // regional chroma, but evaluate bedding in vertical chart space.
        float rock=1.-smoothstep(.45,.89,dot(geometricNormal,skyUp));
        float footprint=max(length(positionDx),length(positionDy));
        if(rock>.002&&footprint<50.) {
            vec3 p=worldPosition;
            float axis=geometricNormal.x*geometricNormal.x/max(.001,dot(geometricNormal.xz,geometricNormal.xz));
            vec3 a=nativeGroundDetail(p.xy,38.,footprint);
            vec3 b=nativeGroundDetail(p.zy,38.,footprint);
            float fold=mix(a.x,b.x,axis);
            vec3 bed=nativeGroundDetail(vec2(.7*p.x+.3*p.z,p.y+8.*fold)*vec2(.3,1.),9.,footprint);
            vec3 strata=mix(base.rgb,vec3(dot(base.rgb,vec3(.21,.72,.07))),.18);
            float relief=clamp(.55*fold+.66*bed.x,-.43,.42);
            base.rgb=mix(base.rgb,strata*(1.+relief),rock);
            vec3 slope=mix(vec3(a.y,a.z,0.),vec3(0.,b.z,b.y),axis)+vec3(0.,bed.z,0.);
            normal=nativeUnit(normal-.21*rock*(slope-geometricNormal*dot(geometricNormal,slope)),normal);
        }
    } else if(terrainProfile!=0u) {
        vec3 clearance=vec3(1.6);
        float natural=0.0;
        if(groundBoundary&&groundFootprint<.6) {
            vec2 uv=nativeGroundAtlasUv(texcoord,vec2(textureSize(nativeNormalMap,0)));
            vec4 field=textureLod(nativeNormalMap,uv,0.0);
            clearance=nativeGroundClearance(field.rgb);
            if(terrainProfile>=4u)natural=(field.a*255.0-128.0)/127.0;
        }
        float surfaceFootprint=max(length(positionDx),length(positionDy));
        pooling=nativeSurveyGroundMaterial(worldPosition,geometricNormal,skyUp,positionDx.xz,positionDy.xz,
            packedSurface,terrainProfile,viewDirection,clearance,natural,surfaceFootprint,material.vegetationUv,
            base.rgb,surface,normal,meanNormalLength);
    } else if(terrain) {
        pooling=nativeGroundMaterial(worldPosition,geometricNormal,skyUp,groundFootprint,1.0,vec2(0),packedSurface.a,
            base.rgb,surface,normal,meanNormalLength);
    }
#ifndef NATIVE_VOXEL_TRANSPARENT
    else if(nativeWeatherCoatingActive()) {
        float exposure=mix(.80,1.0,clamp(surface.x,0.0,1.0));
        bool plant=leafSurface||vegetationDraw;
        if(plant)exposure*=mix(.32,.85,clamp(skyAccess,0.,1.));
        pooling=nativeWeatherCoating(worldPosition,geometricNormal,skyUp,pixelM,plant?1.:0.,exposure,
            base.rgb,surface,normal);
    }
#endif
    float authoredRoughness=clamp(surface.y,.04,1.0);
    float pixelVariance=(1.0-pooling)*min(.16,.16*max(dot(normalDx,normalDx),dot(normalDy,normalDy)));
    float roughness=sqrt(sqrt(min(1.0,pow(authoredRoughness,4.0)+.5*max(0.0,1.0-meanNormalLength)+pixelVariance)));
    float metallic=clamp(surface.z,0.0,1.0);
    float ao=clamp(surface.x,0.0,1.0);
    vec3 lightDirection=voxelFrame.sunDirection.xyz;
    vec3 halfDirection=nativeUnit(viewDirection+lightDirection,normal);
    float nv=max(dot(normal,viewDirection),.001),nl=max(dot(normal,lightDirection),0.0);
    float nh=max(dot(normal,halfDirection),0.0),vh=max(dot(viewDirection,halfDirection),0.0);
    vec2 dielectric=nativeDielectricReflectance(normalAndSpecular.a,pooling);
    vec3 f0=mix(vec3(dielectric.x),base.rgb,metallic);
    float lobe=nativeFresnelLobe(vh);
    float dielectricFresnel=mix(dielectric.x,dielectric.y,lobe);
    vec3 fresnel=nativeMixedFresnel(base.rgb,metallic,dielectricFresnel,lobe);
    float r2=roughness*roughness,r4=r2*r2;
#ifdef NATIVE_HYBRID_LIGHTING
    // Keep the diffuse incident term available to the screen-space bounce.
    // Defer the directional BRDF even on wet ground and tinted conductors.
    bool deferSun=voxelFrame.options.x==0u;
#else
    const bool deferSun=false;
#endif
    vec3 incidentWeight=vec3(0);
    vec3 directDiffuse=(1.0-opticalTransmission)*(1.0-metallic)*(1.0-dielectricFresnel)*base.rgb/pi;

    vec3 direct=vec3(0);
    float leafTransmission=0.0,moonTransmission=0.0;
    float lunarCosine=max(0.0,dot(normal,voxelFrame.moonDirection.xyz));
    if(leafSurface&&!grassSheet) {
        // Thin leaves transmit part of the light incident on the back face.
        // Roots and thicker edges absorb more, and the lit face retains
        // its ordinary diffuse and specular response.
        vec3 leafFace=dot(geometricNormal,viewDirection)>=0.0?geometricNormal:-geometricNormal;
        float transmissionWeight=laminaResponse*(authoredTree?1.:mix(.58,1.,texcoord.y));
        leafTransmission=nativeLeafTransmission(leafFace,viewDirection,lightDirection,transmissionWeight,nl);
        moonTransmission=nativeLeafTransmission(leafFace,viewDirection,voxelFrame.moonDirection.xyz,transmissionWeight,lunarCosine);
    }
    if(grassSheet||shrubSheet) {
        if(spray)canopyLevel=.70+.36*canopyLight.x;
        float openness=vegetationCanopy?.52*canopyLevel*canopyLight.y:smoothstep(.03,.79,canopyLevel);
        if(filament)openness*=1.-.54*smoothstep(.28,.87,texcoord.y);
        leafTransmission=nativeGrassTransmission(face,viewDirection,lightDirection,openness,nl);
        moonTransmission=nativeGrassTransmission(face,viewDirection,voxelFrame.moonDirection.xyz,openness,lunarCosine);
    }
    if(vegetationDraw&&!vegetationCanopy)
        ao*=nativePlantShelter(canopyLight.x,.68+.32*canopyLight.y);
    bool volumeLeaf=grassSheet||shrubSheet||leafSurface;
    float gap=1.,beamThrough=1.,lunarThrough=1.,frontMass=0.;
    if(volumeLeaf) {
        bool groundCover=grassSheet||shrubSheet;
        float overburden=canopyCover*(1.-canopyLevel);
        gap=groundCover?exp(-.92*overburden):clamp(skyAccess,.08,1.);
        bool scrub=material.vegetationUv.x==-6.;
        if(!groundCover) {
            float skyDepth=nativeWoodDepth(material.pose,worldPosition,skyUp,gap,pixelM,scrub,needles);
            // View and reverse chords give a continuous estimate of the
            // density ahead of a leaf and the support behind it. Use the
            // same envelope for branch meshes and distant optical slabs.
            float density=voxelFrame.plantResponse.y;
            float frontTau=nativeWoodDepth(material.pose,worldPosition,viewDirection,gap,pixelM,scrub,needles);
            float rearTau=nativeWoodDepth(material.pose,worldPosition,-viewDirection,gap,pixelM,scrub,needles);
            float canopyBody=1.-exp(-density*(frontTau+rearTau));
            float shelter=1.-clamp(material.surface.x,0.,1.);
            frontMass=1.-exp(-density*frontTau*(.34+.46*shelter));
            float sideGap=gap*(1.-canopyBody*(.15+.28*shelter));
            gap=mix(sideGap,exp(-skyDepth*density),.48);
            gap*=1.-.25*frontMass;
        }
        if(voxelFrame.sunDirection.w>.5) {
            vec3 moon=voxelFrame.moonDirection.xyz;
            float lunarDepth=groundCover?
                nativeCoverDepth(canopyRoot,canopyLevel,canopyHeight,canopyCover,pixelM,shrubSheet,moon):
                nativeWoodDepth(material.pose,worldPosition,moon,gap,pixelM,scrub,needles);
            lunarThrough=exp(-lunarDepth*voxelFrame.plantResponse.y);
            if(leafSurface)lunarThrough*=clamp(material.surface.y,0.,1.);
        } else if(dot(skyUp,lightDirection)>0.) {
            float tau=groundCover?
                nativeCoverDepth(canopyRoot,canopyLevel,canopyHeight,canopyCover,pixelM,shrubSheet,lightDirection):
                nativeWoodDepth(material.pose,worldPosition,lightDirection,gap,pixelM,material.vegetationUv.x==-6.,needles);
            beamThrough=exp(-tau*voxelFrame.plantResponse.y);
            if(leafSurface)beamThrough*=clamp(material.surface.y,0.,1.);
        }
    }
    bool solarReceiver=(nl>0.0||leafTransmission>0.0||volumeLeaf)&&nativeSunMayContribute();
    bool lunarReceiver=(lunarCosine+moonTransmission)>0.0&&voxelFrame.sunDirection.w>0.5;
    float visibility=1.0;
    if(solarReceiver||lunarReceiver) {
        vec3 receiver=geometricNormal;
        bool followReceiverPlane=terrain||vegetationCanopy||material.glassOptics.w>.5;
        if(followReceiverPlane) {
            // Match each shadow tap to the actual ground or grass crown
            // plane, independently of the shading normal and leaf texture.
            receiver=nativeUnit(cross(positionDx,positionDy),geometricNormal);
            if(dot(receiver,geometricNormal)<0.0)receiver=-receiver;
        }
        if(leafSurface&&dot(receiver,lightDirection)<0.)receiver=-receiver;
        visibility=nativePagedSunVisibility(worldPosition,receiver,followReceiverPlane);
        if(lining==1.&&dot(receiver,lightDirection)>.015) {
            // Actual relief projects 0.205 m with a 0.027 m skin.
            // Bound the shadow to the finite lip at grazing incidence.
            float cover=.135+.178*max(0.,dot(skyUp,lightDirection))/max(.12,dot(receiver,lightDirection));
            float width=clamp(.014+.65*pixelM,.018,.17);
            float contact=smoothstep(cover-width,cover+width,canopyLight.z);
            visibility=min(visibility,mix(1.,contact,1.-smoothstep(.12,.32,pixelM)));
        }
    }
    // Unlit opaque receivers without cached directional transfer do not
    // consume the expensive cloud-column evaluation.
    vec4 diffuseCache=sampleLobes(material.diffuse,normal);
    vec3 reflectionDirection=reflect(-viewDirection,normal);
    vec4 reflected=sampleLobes(material.reflection,reflectionDirection);
    vec4 meanReflection=(material.reflection[0]+material.reflection[1]+material.reflection[2]+
        material.reflection[3]+material.reflection[4]+material.reflection[5])/6.0;
    bool relight=diffuseCache.a<.99999||meanReflection.a>.00001;
    vec3 sun=solarReceiver||relight?nativeSunAt(worldPosition):voxelFrame.sunRadiance.rgb;
    if(solarReceiver) {
        // Grazing light reflects strongly off the cuticle, but light
        // passed through tissue crosses air interfaces near the leaf normal.
        // Do not attenuate both lobes with the half-vector Fresnel term.
        vec3 throughDiffuse=grassSheet?(1.-dielectric.x)*base.rgb/pi:directDiffuse;
        vec3 leafDiffuse=throughDiffuse*(vec3(.92,1.0,.55)*leafTransmission);
        float facingWeight=nl;
        float windowSun=1.;
        if(lining==3.) {
            vec2 edge=min(canopyLight.xy,1.-canopyLight.xy);
            windowSun=.18*smoothstep(.0,.115+pixelM,min(edge.x,edge.y));
        }
        vec3 directSpecular=vec3(0);
        if(deferSun)incidentWeight=sun*(visibility*beamThrough*(1.-frontMass));
        else directSpecular=fresnel*nativeGgxDistributionVisibility(nh,nv,nl,r4);
        direct=((directDiffuse*windowSun+directSpecular)*facingWeight+leafDiffuse)*visibility*beamThrough*sun;
        if(volumeLeaf) {
            // Resolved shadows gate direct irradiance. A shaded leaf can
            // still receive diffuse light through adjacent crown openings.
            float forward=max(0.,-dot(lightDirection,viewDirection));
            float tissue=grassSheet?.83:shrubSheet?.64:laminaResponse;
            vec3 trans=vec3(.18,.34,.082)*tissue*voxelFrame.plantResponse.x;
            vec3 scatter=nativeCanopyScatter(base.rgb+trans,gap,1.-visibility*beamThrough);
            // Only unresolved crown gaps supply scattered beam energy
            // behind a blocker. Do not turn opaque building shadows into light.
            float incoming=mix(.18*gap,1.,visibility)*(.29+.71*gap)*(.52+.48*forward*forward);
            direct+=throughDiffuse*sun*scatter*incoming;
        }
    }
    direct+=directDiffuse*(lunarCosine+vec3(.92,1.,.55)*moonTransmission)*voxelFrame.moonRadiance.rgb*lunarThrough*(lunarReceiver?visibility:1.0);
    direct+=directDiffuse*nativeLightningDiffuse(worldPosition,normal);
    // The imported preview and clipped voxel surface use the same local
    // irradiance and BRDF as the explicitly lit solid view.
    if(!deferSun)for(uint lamp=0u;lamp<voxelFrame.pointLightInfo.x;++lamp) {
        NativeSurfacePointLight source=voxelFrame.pointLights[lamp];
        vec3 offset=source.positionRadius.xyz-worldPosition;
        float squaredDistance=dot(offset,offset);
        float distanceM=sqrt(squaredDistance),rangeM=source.intensityRange.w;
        if(distanceM<=1.e-6||distanceM>=rangeM)continue;
        vec3 direction=offset/distanceM;
        float nLight=dot(normal,direction);
        if(nLight<=0.0)continue;
        vec3 halfLocal=nativeUnit(viewDirection+direction,normal);
        float nHalf=max(dot(normal,halfLocal),0.0),vHalf=max(dot(viewDirection,halfLocal),0.0);
        float localLobe=nativeFresnelLobe(vHalf);
        float localDielectric=mix(dielectric.x,dielectric.y,localLobe);
        vec3 localFresnel=nativeMixedFresnel(base.rgb,metallic,localDielectric,localLobe);
        float localTerm=nHalf*nHalf*(r4-1.0)+1.0;
        float localDistribution=r4/max(pi*localTerm*localTerm,1.e-7);
        float localGeometry=.5/max(nLight*sqrt(nv*nv*(1.0-r4)+r4)+nv*sqrt(nLight*nLight*(1.0-r4)+r4),1.e-5);
        vec3 localDiffuse=(1.0-opticalTransmission)*(1.0-metallic)*(1.0-localDielectric)*base.rgb/pi;
        float edge=1.0-smoothstep(.8,1.0,distanceM/rangeM);
        float radius=source.positionRadius.w;
        vec3 irradiance=source.intensityRange.rgb*(edge*nLight/max(radius*radius,squaredDistance));
        direct+=(localDiffuse+localFresnel*localDistribution*localGeometry)*irradiance;
    }

    float ambientDielectric=dielectric.y*nativeAmbientFresnel(vec3(mix(.04,.0204,pooling)),roughness,nv).x;
    vec3 ambientFresnel=mix(vec3(ambientDielectric),nativeAmbientFresnel(base.rgb,roughness,nv),metallic);
    vec3 diffuseResponse=(1.0-opticalTransmission)*(1.0-metallic)*(1.0-ambientDielectric)*base.rgb*ao;
    vec3 skyIrradiance=nativeWeatherSky(worldPosition,normal);
    vec3 skyWeight=vec3(mix(.37,1.0,dot(normal,skyUp)*.5+.5));
    if(leafSurface) {
        // Diffuse skylight also enters the upper side of a thin leaf.
        // Transfer only the missing hemisphere, in the same linear units.
        float lamina=clamp(laminaResponse*(authoredTree?1.:mix(.55,.95,clamp(texcoord.y,0.,1.)))*voxelFrame.plantResponse.x,0.,1.);
        skyWeight+=(1.-skyWeight)*vec3(.83,1.,.43)*lamina;
    }
    if(volumeLeaf) {
        vec3 tissue=base.rgb+vec3(.105,.25,.048)*voxelFrame.plantResponse.x;
        vec3 scattered=nativeCanopyScatter(tissue,gap,1.-gap);
        skyWeight*=mix(vec3(1.),vec3(gap)+scattered,.42*voxelFrame.plantResponse.y);
        // Intervening leaves replace a fraction of the directional light
        // with diffuse inter-leaf transport; no additive glow in shadow.
        vec3 forwardScatter=nativeCanopyScatter(tissue,gap,frontMass);
        direct*=1.-frontMass;
        skyWeight=skyWeight*(1.-frontMass)+forwardScatter*gap;
    }

    vec3 overhead=voxelFrame.skyRadiance.rgb;
    if(relight||lining==3.)overhead=nativeWeatherSky(worldPosition,skyUp);
    if(relight) {
        vec3 sunDelta=voxelFrame.sunDirection.w>.5?vec3(0.):sun-voxelFrame.sunRadiance.rgb;
        vec3 skyDelta=overhead-voxelFrame.skyRadiance.rgb;
        vec3 diffuseShift=vec3(0),mirrorShift=vec3(0),meanShift=vec3(0);
        for(int i=0;i<6;++i) {
            int axis=i/2;
            float signAxis=(i%2)==0?1.:-1.;
            float d=max(0.,signAxis*normal[axis]);
            float r=max(0.,signAxis*reflectionDirection[axis]);
            vec3 m=nativeRelight(material.transport[i],true,sunDelta,skyDelta);
            diffuseShift+=d*d*nativeRelight(material.transport[i],false,sunDelta,skyDelta);
            mirrorShift+=r*r*m;
            meanShift+=m/6.;
        }
        diffuseCache.rgb=max(vec3(0),diffuseCache.rgb+diffuseShift);
        reflected.rgb=max(vec3(0),reflected.rgb+mirrorShift);
        meanReflection.rgb=max(vec3(0),meanReflection.rgb+meanShift);
    }
    // A thin canopy intercepts the opposite hemisphere as well. Exchange
    // radiance between sides instead of adding a constant ambient floor.
    if(volumeLeaf) {
        float tissue=grassSheet?.66:shrubSheet?.48:laminaResponse;
        vec3 transfer=vec3(.16,.32,.075)*clamp(tissue*voxelFrame.plantResponse.x,0.,1.);
        vec4 back=sampleLobes(material.diffuse,-normal);
        // A leaf and its back share the same local cloud cover. Keep the
        // directional sky moment, without taking five more shadow samples.
        vec3 rearSky=nativeDiffuseSkyAt(worldPosition,-normal);
        vec3 cloudGain=skyIrradiance/max(nativeDiffuseSkyAt(worldPosition,normal),vec3(1.e-8));
        vec3 backSky=rearSky*cloudGain*mix(.37,1.,.5-.5*dot(normal,skyUp));
        vec3 front=skyIrradiance*skyWeight*diffuseCache.a+diffuseCache.rgb;
        vec3 rear=backSky*back.a+back.rgb;
        diffuseCache.rgb+=transfer*(.28+.72*gap)*(rear-front);
    }
    vec3 indirect=diffuseResponse*max(vec3(0),skyIrradiance*skyWeight*diffuseCache.a+diffuseCache.rgb);
    if(lining==3.) {
        // The opaque backing in a survey window represents the room. Its
        // diffuse light comes through the aperture, never from a sunlit wall.
        float edge=min(min(canopyLight.x,1.-canopyLight.x),min(canopyLight.y,1.-canopyLight.y));
        float aperture=smoothstep(.0,.115+pixelM,edge);
        float pass=(1.-ambientDielectric)*(.81+.12*aperture);
        // The probe for a whole shell can be inside the wall. Use the
        // outward-facing hemisphere at the opening for the exposed part
        // of the reveal. This term follows night and cloud occlusion, and
        // replaces coarse ambient transport instead of adding emission.
        vec3 opening=mix(skyIrradiance*skyWeight,overhead,.22);
        vec3 room=base.rgb*mix(overhead*diffuseCache.a+diffuseCache.rgb,
                               opening,.48*aperture);
        indirect=mix(indirect,room*pass*(.34+.42*aperture),.72);
    }
    reflected=mix(reflected,meanReflection,roughness*roughness);
    // Prefilter broad reflections from coarse dry ground into the shared
    // sky irradiance. Close surfaces and clear reflective lobes keep their
    // original directional atmosphere evaluation.
    float environmentRoughness=roughness;
    if(terrain&&pooling<.001)
        environmentRoughness+=.13*smoothstep(.63,.76,roughness)*smoothstep(.04,.24,groundFootprint);
    if(voxelFrame.waterCounts.y==1u&&(terrain||volumeLeaf)&&pooling<.001&&metallic<.02)
        environmentRoughness+=.17*smoothstep(.54,.68,roughness)*smoothstep(.012,.065,pixelM);
    vec3 environment=nativeGlossySky(worldPosition,reflectionDirection,environmentRoughness);
    float specularOcclusion=clamp(pow(nv+ao,exp2(-16.0*roughness-1.0))-1.0+ao,0.0,1.0);
    // Approximate the missing higher-order microfacet scattering of the
    // single-scatter lobe, bounded on rough metallic materials.
    vec3 energyCompensation=1.0+f0*(roughness*roughness*.45);
    vec3 specularResponse=(terrain||vegetationDraw)?ambientFresnel*specularOcclusion*energyCompensation:
        specularOcclusion*nativeEnvironmentGgx(f0,mix(vec3(dielectric.y),vec3(1),metallic),roughness,nv);
    vec3 specular=specularResponse*(reflected.rgb+max(1.0-reflected.a,0.0)*environment);
    vec3 transmission=vec3(0);
#ifdef NATIVE_VOXEL_TRANSPARENT
    vec3 throughWeight=vec3(0);
    if(opticalTransmission>0.0) {
        vec3 attenuation;
        vec3 background=glassBackground(material,face,viewDirection,attenuation);
        throughWeight=clamp(base.rgb,vec3(0),vec3(1))*attenuation*(1.0-ambientFresnel)*
            opticalTransmission*(1.0-metallic);
        transmission=background*throughWeight;
    }
#endif
    vec3 value=direct+indirect+specular+transmission+radianceEmissive;
    uint layer=voxelFrame.options.x;
#ifndef NATIVE_VOXEL_TRANSPARENT
    // A transport diagnostic still needs an illuminated opaque snapshot to
    // evaluate the paths. The graph isolates the result after the trace.
    if(voxelFrame.options.y!=0u)layer=0u;
#endif
    switch(layer) {
        case 1u: value=direct; break;
        case 2u: value=indirect; break;
        case 3u: value=specular; break;
        case 4u: value=transmission; break;
        case 5u: value=radianceEmissive; break;
        case 6u: value=base.rgb; break;
        case 7u: value=normal*.5+.5; break;
        case 8u: value=vec3(roughness,metallic,ao); break;
        case 9u: value=vec3(roughness); break;
        case 10u: value=vec3(metallic); break;
        case 11u: value=vec3(ao); break;
        case 12u: value=nativeCameraNormal(normal); break;
        case 13u: value=nativeCameraNormal(face); break;
    }
#ifdef NATIVE_VOXEL_TRANSPARENT
    if(layer==0u) {
        vec3 beam;
        vec3 foreground=nativeAirTransmission(vec3(0),worldPosition,beam);
        // The refracted opaque buffer already contains the camera-to-pane air.
        value=beam*(direct+indirect+specular+radianceEmissive)+foreground*(1.0-throughWeight)+transmission;
    }
    float coverage=clamp(base.a,0.0,1.0);
    linearColor=vec4(max(value,vec3(0))*coverage,coverage);
#else
    if(layer==0u) {
        // For an orbital catalog lacking a marine mask, the deep-blue
        // imagery and low elevation identify only distant marine receivers.
        bool orbitalSeaSurface=voxelFrame.celestial.y>0.0&&terrain&&
            base.b>max(base.r,base.g)*1.45&&nativeAltitude(worldPosition)<100.0;
        vec3 transmittance;
        value=nativeAirTransmissionAt(voxelFrame.eye.xyz,value,worldPosition,transmittance,orbitalSeaSurface);
#ifdef NATIVE_HYBRID_LIGHTING
        if(voxelFrame.options.x==0u||voxelFrame.options.x==2u||voxelFrame.options.x==3u) {
            vec3 specularWeight=specularResponse*transmittance;
            // The sign identifies a broad terrain receiver for screen GI.
            // Wet patches and models retain the full screen-space correction.
            bool wetGround=terrain&&voxelFrame.metrics.z>.002;
            lightsNormal=vec4(normal,wetGround?2.+roughness:
                (terrain||stone||vegetationDraw||wood)&&pooling<.001?-roughness:roughness);
            if(deferSun) {
                lightsNormal.w+=sign(lightsNormal.w)*(volumeLeaf?nativeCanopyResolveTag:nativeSunResolveTag);
                // Leaf backlighting is resolved before the solar lobe. Preserve
                // its optical openness for diffuse transport between surfaces.
                lightsSolar=nativeMaterialCode(incidentWeight,f0,mix(dielectric.y,1.,metallic),
                    base.rgb*(1.-metallic),transmittance,dielectric.y,pooling,volumeLeaf?clamp(gap,0.,1.):0.);
            }
            lightsDiffuseResponse=vec4(diffuseResponse*transmittance,specularWeight.r);
            lightsIndirectFallback=vec4(indirect*transmittance,specularWeight.g);
            lightsSpecularFallback=vec4(specular*transmittance,specularWeight.b);
        }
#endif
    }
    linearColor=vec4(max(value,vec3(0)),base.a);
    objectId=material.flags.x;

    if(material.flags.y!=0u&&previousClip.w>0.0) {
        vec3 oldNdc=previousClip.xyz/previousClip.w;
        if(oldNdc.z>=0.0&&oldNdc.z<=1.0&&all(lessThanEqual(abs(oldNdc.xy),vec2(1.0)))) {
            vec2 oldUv=oldNdc.xy*.5+.5;
            vec2 currentUv=gl_FragCoord.xy*voxelFrame.metrics.xy;
            motion=vec4(oldUv-currentUv,oldNdc.z,1.0);
        }
    }
    // Private resolve tag. Preserve motion.xyz and the valid/invalid
    // sign so the spatial pass works even on a frame with no history.
    if(lining>.5)motion.w=motion.w>.5?3.5:-3.5;
    else if(filament)motion.w=(motion.w>.5?1.:-1.)*(2.+bladeCoverage);
    else if(crownEdge)motion.w=(motion.w>.5?1.:-1.)*(4.+leafCoverage);
    else if(terrain&&voxelFrame.metrics.z>.002&&roughness<.62)
        motion.w=(motion.w>.5?1.:-1.)*(6.+roughness);
#endif
}
