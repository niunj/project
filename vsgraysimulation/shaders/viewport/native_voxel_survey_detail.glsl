#ifndef NATIVE_VOXEL_SURVEY_DETAIL_GLSL
#define NATIVE_VOXEL_SURVEY_DETAIL_GLSL
// 2 x 2 linear PBR charts, each with a 32 texel periodic gutter. The
// explicit LOD is independent of the wrap and of divergent material masks.
vec4 surveyLayer(vec2 plane,vec2 quadrant,float metres,float footprint) {
    const mat2 turn=mat2(.8,.6,-.6,.8);
    vec2 dims=vec2(textureSize(emissiveMap,0));
    // Recover the chart aspect even if the resident page starts at a lower mip.
    vec2 uv=(quadrant*1088.+32.+fract(turn*plane/metres)*1024.)/(dims*(2176./dims.x));
    float level=clamp(log2(max(1.,footprint*1024./metres)),0.,4.);
    vec4 field=textureLod(emissiveMap,uv,level);
    field.r-=128./255.;
    field.gb=transpose(turn)*(2.*field.gb-1.);
    return field;
}

void surveyRelief(vec3 p,vec3 face,float footprint,float rock,float soil,float asphalt,
                  float concrete,float grass,float paint,inout vec3 base,inout vec3 surface,
                  inout vec3 bump) {
    float near=1.-smoothstep(.019,.079,footprint);
    if(near<.001)return;
    // Blend slope-facing projections in world metres. No slope can expose
    // a stretched orthographic detail map on a vertical outcrop.
    vec3 axis=face*face;
    axis*=axis;
    axis/=max(.0001,axis.x+axis.y+axis.z);
    float contrast=0.,roughness=0.,total=0.;
    vec3 grain=vec3(0);
    if(rock>.01) {
        for(int i=0;i<3;++i) {
            float w=axis[i]*rock;
            if(w<.005)continue;
            vec2 plane=i==0?p.zy:i==1?p.xz:p.xy;
            vec4 bed=surveyLayer(plane,vec2(0),2.7,footprint);
            // Decouple the larger ledges from the orientation of fine grit.
            vec4 grit=surveyLayer(vec2(-plane.y,plane.x)+.48,vec2(0),1.13,footprint);
            grit.gb=vec2(grit.b,-grit.g);
            vec4 field=mix(bed,grit,.28);
            contrast+=w*1.48*field.r;
            grain+=w*(i==0?vec3(0.,field.b,field.g):i==1?vec3(field.g,0.,field.b):vec3(field.gb,0.));
            roughness+=w*field.a;
            total+=w;
        }
    }
    vec3 coverage=vec3(soil,asphalt*(1.-soil)*(1.-paint),concrete)*(1.-grass)*(1.-rock);
    for(int i=0;i<3;++i) {
        float w=coverage[i];
        if(w<.01)continue;
        vec2 slot=i==0?vec2(1,0):i==1?vec2(0,1):vec2(1);
        vec4 field=surveyLayer(p.xz,slot,i==0?1.3:i==1?3.:2.,footprint);
        contrast+=w*field.r*(i==0?1.1:i==1?.87:.65);
        grain+=w*vec3(field.g,0.,field.b);
        roughness+=w*field.a;
        total+=w;
    }
    // Atlas 2 has the same periodic gutters. Use the physical scan spans.
    // No new coverage on painted lines, paving, snow or projecting rock.
    float porous=(1.-clamp(max(asphalt,concrete)+paint,0.,1.))*(1.-rock);
    float natural=porous*clamp(soil+grass,0.,1.);
    if(natural>.01&&textureSize(emissiveMap,0).y>=2*textureSize(emissiveMap,0).x) {
        float luminance=dot(base,vec3(.2126,.7152,.0722));
        // Dark cover is only a prior for litter, never a tree placement.
        float duff=(1.-smoothstep(.033,.116,luminance))*grass;
        vec4 earth=surveyLayer(p.xz+vec2(.16,.38),vec2(0,2),1.30,footprint);
        vec4 turf=surveyLayer(p.xz,vec2(1,2),2.51,footprint);
        vec4 stones=surveyLayer(vec2(-p.z,p.x),vec2(0,3),3.,footprint);
        stones.gb=vec2(stones.b,-stones.g);
        vec4 leaves=surveyLayer(p.xz,vec2(1,3),3.15,footprint);
        float gravel=clamp(.18+.52*(1.-face.y)+.62*stones.r-.43*earth.r,.03,.89);
        float live=clamp(grass+grass*(1.-grass)*1.5*(turf.r-earth.r),0.,1.);
        vec4 field=mix(mix(earth,stones,gravel),turf,live);
        field=mix(field,leaves,duff);
        float w=natural*(1.-smoothstep(.012,.054,footprint));
        contrast+=w*field.r*1.42;
        grain+=w*vec3(field.g,0.,field.b);
        roughness+=w*field.a;
        total+=w;
    }
    if(total<=.001)return;
    float influence=near/max(1.,total);
    base*=1.+influence*clamp(contrast,-.57,.60);
    bump-=grain*influence*.86;
    surface.y=mix(surface.y,clamp(roughness/total,.35,.98),.48*influence*total);
}
#endif
