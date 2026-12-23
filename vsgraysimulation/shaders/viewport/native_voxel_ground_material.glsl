#ifndef NATIVE_VOXEL_GROUND_MATERIAL_GLSL
#define NATIVE_VOXEL_GROUND_MATERIAL_GLSL

#include "native_voxel_hydrometeors.glsl"

vec3 nativeGroundNoise(vec2 coordinate) {
    // Always hash the integer corner itself. Adding an offset after a
    // floating point dot product used to give adjacent cells different
    // values for the same shared corner, especially at centimetre scales.
    ivec2 cell=ivec2(floor(coordinate));
    vec2 fraction=fract(coordinate);
    vec2 weight=fraction*fraction*fraction*(fraction*(fraction*6.-15.)+10.);
    vec2 slope=30.*fraction*fraction*(fraction-1.)*(fraction-1.);
    vec4 values=vec4(nativeWeatherVoxelRandom(uvec3(cell,19)),
        nativeWeatherVoxelRandom(uvec3(cell+ivec2(1,0),19)),
        nativeWeatherVoxelRandom(uvec3(cell+ivec2(0,1),19)),
        nativeWeatherVoxelRandom(uvec3(cell+ivec2(1,1),19)));
    float low=mix(values.x,values.y,weight.x),high=mix(values.z,values.w,weight.x);
    return vec3(mix(low,high,weight.y),
        slope.x*mix(values.y-values.x,values.w-values.z,weight.y),slope.y*(high-low));
}

// The detail is stationary in the terrain chart. Band limiting each scale
// keeps the aggregate from forming parallel grooves or shimmering under motion.
vec3 nativeGroundDetail(vec2 coordinate,float scale,float footprint) {
    float visible=1.0-smoothstep(.20,.68,footprint/scale);
    if(visible<=0.0)return vec3(0);
    vec3 sampleValue=nativeGroundNoise(coordinate/scale);
    return vec3(sampleValue.x-.5,sampleValue.yz)*visible;
}

#include "native_voxel_shore.glsl"
#include "native_voxel_meadow.glsl"

// Carry the stem orientation into the filtered field. Gusts change the
// projected area and slope, never the position of the underlying ortho.
vec3 nativeMeadowWave(vec2 root,float footprint) {
    float envelope=1.-smoothstep(.38,1.85,footprint);
    if(envelope<=0.)return vec3(0);
    vec2 bend=grassWindBend(voxelFrame.grassWind,voxelFrame.grassBasis,root,.5,1.);
    // The two bands represent small fans and larger patches. Resolve lit
    // tips separately from sheltered hollows as the blade geometry recedes.
    vec3 tuft=nativeGroundDetail(root-.12*bend,.41,footprint);
    const mat2 turn=mat2(.8,-.6,.6,.8);
    vec2 centre=turn*(root-bend*(.046+.055*tuft.x));
    vec3 fans=nativeGroundDetail(centre,.137,footprint);
    float lay=length(bend)-.54*voxelFrame.grassBasis.z;
    vec2 tilt=bend*(.44+.27*tuft.x);
    float ripple=.43*lay+.24*tuft.x+.44*fans.x;
    vec2 slope=.17*tuft.yz+.28*(transpose(turn)*fans.yz);
    return envelope*vec3(clamp(ripple,-.47,.54),tilt+slope);
}

const vec3 nativeGrassRoot=vec3(.066,.084,.028);

vec3 nativeTurfCanopy(vec2 chart,vec3 face,vec3 viewing,vec3 sunlight,float footprint) {
    // Evaluate the top of the grass mat in a shallow, ground-rooted layer.
    // The coarse band keeps continuous coverage as fine blades fall below
    // pixel resolution. Fine relief follows the slant of the viewing ray.
    const mat2 rotation=mat2(.8,.6,-.6,.8);
    vec2 position=rotation*chart;
    float close=1.0-smoothstep(.025,.15,footprint);
    vec2 sight=rotation*viewing.xz/max(.25,dot(face,viewing));
    vec3 crown=nativeGroundDetail(position+vec2(5.81,31.47),.23,footprint);
    if(close<=0.0)return vec3(crown.x*.13,transpose(rotation)*(.09*crown.yz));
    // One predictor followed by a refined sample in the same continuous
    // field. Clamp shallow rays so samples stay inside the near plant mat.
    vec2 shift=clamp(sight,vec2(-2.2),vec2(2.2))*.035*close;
    vec3 tips=nativeGroundDetail(position+shift*(1.0+crown.x)+vec2(-2.63,17.28),.044,footprint);
    float rayHeight=clamp(.66+.58*tips.x+.46*crown.x,.22,1.);
    tips=nativeGroundDetail(position+shift*rayHeight+vec2(-2.63,17.28),.044,footprint);
    vec2 lightStep=rotation*sunlight.xz*.026/max(.45,dot(sunlight,face));
    vec3 beside=nativeGroundDetail(position+shift*rayHeight+lightStep+vec2(-2.63,17.28),.044,footprint);
    float coverShade=clamp((beside.x-tips.x)*1.1,0.,.53)*max(0.,dot(face,sunlight));
    float luminance=.21*crown.x+close*(.43*tips.x-.16*coverShade);
    vec2 slope=transpose(rotation)*(.12*crown.yz+close*.31*tips.yz);
    return vec3(luminance,slope);
}

vec2 nativeRainRipples(vec3 position,float time,float rainRate) {
    const float cellWidth=.18;
    vec2 point=position.xz/cellWidth;
    ivec2 first=ivec2(floor(point-.5));
    int layer=int(floor(position.y/.28));
    vec2 ripple=vec2(0);
    float events=smoothstep(.4,22.0,rainRate);
    for(int i=0;i<4;++i) {
        ivec2 cell=first+ivec2(i&1,i>>1);
        uvec3 key=uvec3(cell.x,layer,cell.y);
        float seed=nativeWeatherVoxelRandom(key+uvec3(7,3,5));
        float clock=time*mix(1.1,3.5,seed)+seed*12.6;
        uint eventId=uint(int(floor(clock)));
        key+=uvec3(eventId*293u,0,eventId*331u);
        vec3 sampleValues=unpackUnorm4x8(nativeWeatherVoxelHash(key)).rgb;
        float presence=smoothstep(sampleValues.z-.20,sampleValues.z+.11,events);
        if(presence<=.001)continue;
        vec2 delta=point-vec2(cell)-(.1+.8*sampleValues.xy);
        float age=fract(clock);
        float radius=length(delta);
        float travel=age*mix(.66,1.44,seed);
        float wave=radius-travel;
        float envelope=smoothstep(0.0,.09,age)*(1.0-smoothstep(.40,1.0,age));
        envelope*=1.0-smoothstep(.018,.22,abs(wave));
        ripple+=delta/max(.001,radius)*cos(wave*mix(15.0,22.0,seed))*envelope*presence;
    }
    return ripple;
}

bool nativeWeatherCoatingActive() {
    return max(voxelFrame.metrics.z,voxelFrame.metrics.w)>.002;
}

float nativeWeatherCoating(vec3 position,vec3 face,vec3 up,float footprint,float vegetation,float exposure,
                            vec2 storage,inout vec3 base,inout vec3 surface,inout vec3 normal) {
    if(!nativeWeatherCoatingActive()||exposure<=.001)return 0.0;
    float normalUp=clamp(dot(face,up),0.0,1.0);
    if(dot(face,up)<-.04)return 0.0;
    // Reconstruct the equivalent precipitation load in the scene timeline.
    // The voxel field moves and retains that load locally for rendering.
    float waterMm=-.62*log(max(.0001,1.0-clamp(voxelFrame.metrics.z,0.0,1.0)));
    float snowMm=-3.25*log(max(.0001,1.0-clamp(voxelFrame.metrics.w,0.0,1.0)));
    float slope=sqrt(max(0.0,1.0-normalUp*normalUp));
    vec2 wind=voxelFrame.precipitationWind.xy;
    float speed=length(wind);
    vec2 along=speed>.05?wind/speed:vec2(1.0,0.0);
    float drive=smoothstep(1.2,12.0,speed);
    float lee=dot(face.xz,along)*drive;

    // Vertical exposed surfaces shed runoff along gravity. Use a stationary
    // chart, so that an old rain film does not turn with the live wind.
    float runoff=(1.-smoothstep(.04,.56,normalUp))*exposure;
    float pore=(1.-surface.z)*smoothstep(.18,.86,surface.y);
    if(runoff>.001 && waterMm>.008) {
        vec3 chart=position*vec3(2.7,.39,2.7);
        float streak=mix(nativeWeatherVoxelField(chart,uvec3(13,79,97)).x,.5,smoothstep(.06,.39,footprint));
        float film=runoff*(1.-exp(-waterMm*(.36+.86*streak)))*(.32+.65*streak);
        base*=1.-film*pore*mix(.32,.16,vegetation);
        surface.y*=1.-.29*film;
    }
    if(normalUp<=.08)return 0.0;

    // Neighboring terrain-chart cells retain coherent deposits through
    // height changes. The lattice stays fixed through wind shifts, while
    // the local leeward slope still protects snow from being blown away.
    vec4 deposits=nativeWeatherVoxelField(position*vec3(.15,.34,.26),uvec3(29,41,59));
    vec4 small=vec4(.5);
    float patchDetail=1.0-smoothstep(.15,.83,footprint);
    if(patchDetail>.01)small=mix(small,nativeWeatherVoxelField(position*vec3(.92,1.9,1.05),
        uvec3(91,17,11)),patchDetail);
    float capture=clamp(.75+.42*deposits.g+.18*(small.b-.5)+.25*storage.y,.48,1.58);
    float snow=0.0;
    if(snowMm>.008) {
        float holding=smoothstep(.49,.97,normalUp)*mix(1.0,.61,vegetation);
        float drift=max(.13,.44+1.02*deposits.b+.34*(small.r-.5)+.88*lee+.21*storage.x);
        float localDepth=snowMm*exposure*holding*drift;
        float thaw=smoothstep(.07,.92,waterMm)*(1.0-smoothstep(1.3,4.2,localDepth))*(1.0-deposits.b);
        float coverThreshold=mix(.50,1.53,.66*small.a+.34*deposits.b);
        snow=smoothstep(.26*coverThreshold,2.65*coverThreshold,localDepth*(1.0-.48*thaw));
        float slush=smoothstep(.10,1.03,waterMm)*(1.0-smoothstep(.80,4.5,localDepth));
        float crust=mix(.92,1.055,.57*small.g+.43*deposits.a);
        vec3 snowAlbedo=mix(vec3(.80,.83,.855),vec3(.52,.56,.60),slush)*crust;
        base=mix(base,snowAlbedo,snow);
        surface.y=mix(surface.y,mix(.87,.60,slush),snow);
        surface.z*=1.0-snow;
        normal=nativeUnit(mix(normal,face,.57*snow),face);
        if(snow>.01&&footprint<.42) {
            // Wind-aligned drifts survive at oblique angles. A finer
            // isotropic crust fades when its period falls below a pixel.
            vec2 side=vec2(-along.y,along.x);
            vec2 chart=vec2(dot(position.xz,along),dot(position.xz,side));
            vec3 ridge=nativeGroundDetail(chart*vec2(mix(1.,.36,drive),1.),.58,footprint);
            vec3 grains=nativeGroundDetail(position.xz,.058,footprint);
            vec2 g=.060*drive*(along*.36*ridge.y+side*ridge.z)+.038*grains.yz;
            vec3 slope=snow*(1.-.75*slush)*vec3(g.x,0,g.y);
            normal=nativeUnit(normal-slope+face*dot(face,slope),face);
            surface.y=clamp(surface.y+snow*(.075*grains.x+.048*ridge.x),.04,1.);
        }
    }
    if(waterMm<=.008)return 0.0;
    float localWater=waterMm*capture*exposure*mix(1.0,.73,vegetation);
    float damp=(1.0-exp(-localWater/.66))*mix(.23,1.0,normalUp)*(1.0-snow);
    // Darken porous diffuse substrates. A drained leaf or glazed panel
    // retains more of its base colour than rough concrete and exposed soil.
    float uptake=mix(.09,.40,pore)*mix(1.,.52,vegetation);
    base*=1.-uptake*damp;
    surface.y*=1.-damp*mix(.32,.21,vegetation);

    // Slopes shed liquid. Actual nearby solid banks (when supplied) lower
    // the spill threshold; unresolved depressions use the voxel field.
    float drainage=max(1.0-smoothstep(.032,.17,slope),
        storage.x*.46*(1.0-smoothstep(.11,.30,slope)));
    if(drainage<.002||damp<.025)return 0.0;
    float fill=1.0-exp(-max(0.0,localWater-.16)/3.2);
    // Wetness is not standing water. Keep reflections broken across
    // porous surfaces until the storage threshold is actually exceeded.
    float rim=.16+.62*deposits.r+.22*small.g+.22*vegetation+.075*pore-.15*storage.x;
    float edgeWidth=mix(.061,.119,smoothstep(.06,.64,footprint));
    float spread=1.0-smoothstep(fill-edgeWidth,fill+edgeWidth,rim);
    spread*=smoothstep(.0,.32,fill-rim+edgeWidth);
    float pool=drainage*(1.0-clamp(vegetation,0.,1.))*(1.0-snow)*smoothstep(.08,.38,localWater)*spread;
    if(pool<=.002)return 0.0;
    base*=mix(1.0,.62,pool);
    float filmRough=.11+.055*small.b+.12*smoothstep(.02,.24,footprint)+
        .085*smoothstep(.4,14.,voxelFrame.precipitation.x);
    // Mix squared widths. Unresolved patches of film and aggregate
    // broaden the lobe most around the shoreline of a shallow puddle.
    float variance=.026*pool*(1.-pool);
    surface.y=sqrt(min(1.,mix(surface.y*surface.y,filmRough*filmRough,pool)+variance));
    surface.z*=1.0-pool;
    vec3 filmNormal=up;
    float rate=voxelFrame.precipitation.x;
    float rippleVisibility=pool*smoothstep(.45,15.0,rate)*(1.0-smoothstep(.024,.145,footprint));
    if(rippleVisibility>.012) {
        vec2 ripple=.14*rippleVisibility*nativeRainRipples(position,voxelFrame.precipitation.z,rate);
        filmNormal=nativeUnit(up-vec3(ripple.x,0,ripple.y),up);
    }
    normal=nativeUnit(mix(normal,filmNormal,pool+.28*pool*(1.-pool)),face);
    return pool;
}

float nativeWeatherCoating(vec3 position,vec3 face,vec3 up,float footprint,float vegetation,float exposure,
                            inout vec3 base,inout vec3 surface,inout vec3 normal) {
    return nativeWeatherCoating(position,face,up,footprint,vegetation,exposure,vec2(0),base,surface,normal);
}

float nativeGroundMaterial(vec3 position,vec3 face,vec3 up,float footprint,float exposure,vec2 storage,float porosity,
                           inout vec3 base,inout vec3 surface,inout vec3 normal,inout float meanLength) {
    vec2 coordinate=position.xz;
    vec3 medium=nativeGroundDetail(coordinate,4.7,footprint);
    vec3 aggregate=nativeGroundDetail(coordinate+vec2(17.3,4.9),.68,footprint);
    vec3 grain=nativeGroundDetail(coordinate+vec2(5.1,32.7),.11,footprint);
    float slope=1.0-clamp(dot(face,up),0.0,1.0);
    float cliff=smoothstep(.17,.51,slope);
    float reflectance=max(.04,dot(base,vec3(.2126,.7152,.0722)));
    float greenExcess=(base.g-.52*(base.r+base.b))/reflectance;
    float vegetation=smoothstep(.035,.27,greenExcess)*(1.0-cliff);
    // Raster terrain can supply a continuous porosity channel. The all-white
    // legacy alpha leaves RGB-derived ground shading and solid terrain intact.
    bool authored=porosity<.94;
    if(authored)vegetation=smoothstep(.54,.84,porosity);
    float amplitude=.028+.045*cliff;
    if(authored) {
        float hard=1.0-smoothstep(.13,.37,porosity);
        amplitude=mix(.038+.070*cliff,.019,hard)*(1.0-.40*vegetation);
    }
    vec2 gradient=amplitude*(.22*medium.yz+.52*aggregate.yz+.40*grain.yz);
    vec3 bump=voxelFrame.groundResponse.y*vec3(gradient.x,0,gradient.y);
    // Project cliffs into the two vertical charts as well. Gradients are
    // lifted back into the same world tangent plane before perturbing the
    // shading normal. The collision surface and ortho coordinates stay fixed.
    if(cliff>.001&&footprint<3.2) {
        vec3 weights=face*face;
        weights*=weights;
        weights/=max(dot(weights,vec3(1)),.0001);
        vec3 relief=vec3(medium.x,aggregate.x,grain.x)*weights.y;
        vec3 slopes=vec3(gradient.x,0.,gradient.y)*weights.y;
        for(int i=0;i<2;++i) {
            float w=i==0?weights.x:weights.z;
            if(w<.001)continue;
            vec2 chart=i==0?position.zy:position.xy;
            vec3 a=nativeGroundDetail(chart,4.7,footprint);
            vec3 b=nativeGroundDetail(chart+vec2(17.3,4.9),.68,footprint);
            vec3 c=nativeGroundDetail(chart+vec2(5.1,32.7),.11,footprint);
            vec2 g=amplitude*(.22*a.yz+.52*b.yz+.40*c.yz);
            slopes+=w*(i==0?vec3(0,g.y,g.x):vec3(g,0));
            relief+=w*vec3(a.x,b.x,c.x);
        }
        bump=mix(bump,voxelFrame.groundResponse.y*slopes,cliff);
        relief=mix(vec3(medium.x,aggregate.x,grain.x),relief,cliff);
        medium.x=relief.x;aggregate.x=relief.y;grain.x=relief.z;
    }
    normal=nativeUnit(normal-bump+face*dot(bump,face),face);
    meanLength=min(meanLength,1.0-.018*cliff*clamp(footprint/.66,0.0,1.0));

    base*=1.0+medium.x*(.035+.038*cliff)+aggregate.x*(.052+.068*cliff)+grain.x*.053;
    float dryRoughness=mix(.72,.94,vegetation);
    dryRoughness=mix(dryRoughness,.84,cliff);
    if(authored) {
        surface.y=clamp(surface.y+aggregate.x*.048,.12,1.0);
        storage.y+=.30*(1.0-porosity);
    } else {
        surface.y=mix(surface.y,dryRoughness,.68);
    }
    nativeWetShore(position,footprint,vegetation,exposure,base,surface);
    return nativeWeatherCoating(position,face,up,footprint,vegetation,exposure,storage,base,surface,normal);
}

float nativeGroundMaterial(vec3 position,vec3 face,vec3 up,float footprint,float exposure,vec2 storage,inout vec3 base,
                           inout vec3 surface,inout vec3 normal,inout float meanLength) {
    return nativeGroundMaterial(position,face,up,footprint,exposure,storage,1.0,base,surface,normal,meanLength);
}

// Closest two irregular sites give a joint and its analytic normal.
// Fade unresolved joints instead of drawing single-pixel black outlines.
vec3 groundJoint(vec2 p,float pixel) {
    float visibility=1.-smoothstep(.055,.31,pixel);
    if(visibility==0.)return vec3(0);
    ivec2 cell=ivec2(floor(p));
    vec2 local=fract(p);
    vec2 a=vec2(0),b=vec2(0);
    float first=10.,second=10.;
    for(int i=0;i<9;++i) {
        ivec2 d=ivec2(i%3-1,i/3-1);
        vec2 seed=unpackUnorm4x8(nativeWeatherVoxelHash(uvec3(cell+d,97))).xy;
        vec2 r=vec2(d)+.5+.74*(seed-.5)-local;
        float q=dot(r,r);
        if(q<first){second=first;b=a;first=q;a=r;}
        else if(q<second){second=q;b=r;}
    }
    vec2 axis=b-a;
    float inverseLength=inversesqrt(max(.0001,dot(axis,axis)));
    float span=.068+pixel;
    float u=clamp(.5*(second-first)*inverseLength/span,0.,1.);
    float edge=1.-u*u*(3.-2.*u);
    return vec3(.11-edge,-axis*inverseLength*4.*u*(1.-u))*(.068/span)*visibility;
}

vec3 nativeRockGrain(vec2 plane,float footprint) {
    const mat2 orientation=mat2(.94,.342,-.342,.94);
    vec2 chart=orientation*plane;
    vec3 mass=nativeGroundDetail(chart,.91,footprint);
    vec2 broken=chart+vec2(.09,.16)*mass.x;
    vec2 stretch=vec2(1.,1.68);
    vec3 seam=groundJoint(broken*stretch/.58,footprint*2.9);
    vec3 bed=nativeGroundDetail(broken*vec2(1.,3.2),.39,footprint*3.2);
    vec3 grit=nativeGroundDetail(chart-vec2(3.8,15.6),.067,footprint);
    vec3 chips=nativeGroundDetail(chart+vec2(2.4,1.9),.019,footprint);
    float breakage=smoothstep(-.37,.11,mass.x+.32*bed.x);
    vec2 slope=.085*mass.yz+.13*seam.yz*stretch*breakage
        +vec2(.093,.23)*bed.yz+.175*grit.yz+.11*chips.yz;
    return vec3(.18*mass.x+.145*seam.x*breakage+.40*bed.x+.43*grit.x+.29*chips.x,
                transpose(orientation)*slope);
}

void nativeNaturalGroundRelief(vec3 position,vec3 face,float footprint,float soil,float rock,
                               vec3 chip,vec3 fine,inout vec3 base,inout vec3 surface,
                               inout vec3 tangentBump) {
    float detail=1.0-smoothstep(.12,.49,footprint);
    soil*=detail;
    rock*=detail;
    if(soil>.01) {
        vec3 clods=groundJoint(position.xz*9.6+chip.x*.13,footprint*9.6);
        float aggregate=.24*chip.x+.28*fine.x+.145*clods.x;
        tangentBump+=soil*.11*vec3(clods.y,0.,clods.z);
        // Modulate the local measured tone. Keep soil under residual grass
        // or alongside paving in the same color family as the ortho.
        base*=1.0+soil*(vec3(aggregate)+vec3(.034,-.006,-.040));
        tangentBump+=soil*vec3(.16*chip.y+.13*fine.y,0.0,.16*chip.z+.13*fine.z);
        surface.y=mix(surface.y,clamp(.89+.09*chip.x,.81,.96),soil*.75);
        surface.x*=1.0-soil*max(0.0,.035-.19*chip.x);
    }
    if(rock<=.01)return;
    // World-aligned projections resolve fragments on exposed slopes.
    // Their blend is based on slope orientation, with no change in elevation.
    vec3 weights=abs(face);
    weights*=weights;
    weights*=weights;
    weights/=max(.0001,weights.x+weights.y+weights.z);
    vec3 relief=vec3(0);
    float tone=0.0;
    if(weights.x>.035) {
        vec3 field=nativeRockGrain(position.zy,footprint);
        tone+=field.x*weights.x;
        relief+=weights.x*vec3(0.0,field.z,field.y);
    }
    if(weights.y>.035) {
        vec3 field=nativeRockGrain(position.xz,footprint);
        tone+=field.x*weights.y;
        relief+=weights.y*vec3(field.y,0.0,field.z);
    }
    if(weights.z>.035) {
        vec3 field=nativeRockGrain(position.xy,footprint);
        tone+=field.x*weights.z;
        relief+=weights.z*vec3(field.y,field.z,0.0);
    }
    tangentBump+=rock*relief;
    base*=1.0+.54*rock*tone;
    surface.y=mix(surface.y,clamp(.81+.19*tone,.71,.92),rock*.85);
    surface.x*=1.0-rock*clamp(.038-.18*tone,.0,.13);
}

// A DEM and a nadir photo do not measure vertical faces. Fade the stretched
// photo into a world-space rock field as the projection becomes singular.
// Coarse relief and its gradients use the same filtered signal at tile edges.
float nativeBiomeMaterial(vec3 p,vec3 face,vec3 up,float pixel,vec4 weights,bool hasSurveyAtlas,bool modeled,
                          inout vec3 base,inout vec3 surface,inout vec3 normal,inout float meanLength) {
    float grade=clamp(dot(face,up),0.,1.);
    float cliff=1.-smoothstep(.31,.82,grade);
    float glacial=weights.g*smoothstep(.015,.16,base.b-base.r);
    float rock=max(weights.b,cliff*(1.-.68*weights.g))*(1.-.84*glacial);
    float snow=weights.g*(1.-.72*cliff*(1.-glacial));
    float sand=weights.r*(1.-rock);
    float green=weights.a*(1.-cliff);
    surface=vec3(1.,.76+.13*green+.09*sand,0.);
    vec3 bump=vec3(0.);
    if(rock>.01) {
        vec2 along=vec2(.82*p.x+.57*p.z,p.y);
        vec3 mass=nativeGroundDetail(along,12.,pixel);
        vec3 crossBed=nativeGroundDetail(vec2(.57*p.x-.82*p.z,p.y+.4*along.x),4.1,pixel);
        vec3 bed=nativeGroundDetail(vec2(along.x*.74,p.y+mass.x*2.5+.23*along.x+crossBed.x),2.2,pixel);
        vec3 fracture=nativeGroundDetail(vec2(p.x-.68*p.z,p.y)+vec2(bed.x,crossBed.x),.71,pixel);
        float value=dot(base,vec3(.2126,.7152,.0722));
        vec3 stone=vec3(1.,.987,.953)*(.078+.22*min(.48,value));
        // Vertical walls have almost no plan-view texture footprint.
        // Break the orthophoto streaks with joints in cliff coordinates.
        vec3 joint=groundJoint((along+vec2(1.7*crossBed.x,2.4*mass.x))*vec2(.48,.83),pixel);
        float exposed=cliff*rock;
        // Limit how much nadir colour can leak onto a vertical face.
        // Blend two independent vertical projections in the local chart.
        float axis=face.x*face.x/max(.0001,dot(face.xz,face.xz));
        vec3 sx=nativeGroundDetail(p.zy*vec2(.74,1.)+crossBed.x,2.6,pixel);
        vec3 sz=nativeGroundDetail(p.xy*vec2(.89,1.)+mass.x,2.2,pixel);
        float cleft=mix(sz.x,sx.x,axis);
        base=mix(base,stone*(1.+.33*joint.x+.48*cleft),exposed);
        bump+=.21*exposed*mix(vec3(sz.y,sz.z,0.),vec3(0.,sx.z,sx.y),axis);
        bump+=.15*exposed*vec3(.82*joint.y,joint.z,.57*joint.y);
        base*=1.+rock*(.35*mass.x+.22*bed.x+.23*fracture.x+.28*crossBed.x);
        bump+=rock*(.15*vec3(.82*mass.y,mass.z,.57*mass.y)+
              .14*vec3(.57*crossBed.y,crossBed.z,-.82*crossBed.y)+
              .14*vec3(.61*bed.y,bed.z,.42*bed.y)+.12*vec3(fracture.y,fracture.z,-.68*fracture.y));
        nativeNaturalGroundRelief(p,face,pixel,0.,rock,vec3(0),vec3(0),base,surface,bump);
    }
    if(sand>.01) {
        // Elongated wind ripples, phase-warped with a band-limited crest field.
        // The prevailing direction is fixed in the chart. A change in the
        // current gust must not rotate existing ripples around the origin.
        vec2 wind=vec2(.8,.6);
        vec2 q=vec2(dot(p.xz,wind),dot(p.xz,vec2(-wind.y,wind.x)));
        vec3 drift=nativeGroundDetail(q,9.,pixel);
        vec3 scallop=nativeGroundDetail(q*vec2(1.,.36)+drift.x,1.8,pixel);
        vec2 warped=q+vec2(1.15*drift.x+.32*scallop.x,.62*drift.x);
        vec3 ripple=nativeGroundDetail(warped*vec2(1.,.17),.155,pixel);
        vec3 broken=nativeGroundDetail(vec2(warped.x+.26*warped.y,.31*warped.y),.108,pixel);
        float ridge=mix(ripple.x,broken.x,smoothstep(-.36,.38,scallop.x));
        // Wind sorts sand into short, discontinuous, overlapping crests.
        // Fade the periodic lobe before its narrow lee side becomes subpixel.
        float phase=26.*warped.x+1.3*broken.x;
        float patchWeight=smoothstep(-.39,.21,drift.x+.52*scallop.x)*(1.-smoothstep(.024,.078,pixel));
        float crest=patchWeight*(cos(phase)+.28*cos(2.*phase+.8));
        if(modeled) {
            // Cross-dune transport folds around terrain. Use a continuous
            // height signal instead of scattering independent sand meshes.
            vec3 gust=nativeGroundDetail(q*vec2(.65,1.12),3.6,pixel);
            vec3 slip=nativeGroundDetail(q*vec2(.6,.24)+scallop.x,1.45,pixel);
            float trail=warped.x+.62*gust.x+.25*slip.x+.28*p.y;
            float windward=clamp(.6+dot(face.xz,wind),0.,1.);
            float breakUp=smoothstep(-.35,.29,scallop.x+.6*gust.x);
            float secondary=cos(18.*trail+3.2*slip.x+.8*q.y);
            float primary=cos(25.*trail+1.6*ripple.x);
            crest=mix(primary+.23*cos(50.*trail+.6),secondary,breakUp)
                *(.48+.52*windward)*(1.-smoothstep(.022,.102,pixel));
            base*=1.+sand*(.15*slip.x+.14*gust.x+.052*crest);
            bump.xz+=sand*.064*vec2(-wind.y,wind.x)*crest*(gust.z+slip.z);
        }
        vec3 grit=nativeGroundDetail(p.xz,.038,pixel);
        base*=mix(vec3(1),vec3(1.08,1.,.88),sand)*(1.+sand*(.105*drift.x+.092*scallop.x+.045*ridge+.023*crest+.14*grit.x));
        bump.xz+=sand*(wind*(.037*ripple.y+.025*broken.y+.039*scallop.y+.074*crest)+.046*grit.yz);
    }
    if(snow>.01) {
        vec3 drift=nativeGroundDetail(p.xz+vec2(.15,.26)*p.y,5.7,pixel);
        vec3 grain=nativeGroundDetail(p.xz+drift.x,.55,pixel);
        float ice=smoothstep(.015,.18,base.b-base.r)*(1.-smoothstep(.72,.96,grade));
        vec3 firn=mix(vec3(.77,.835,.90),vec3(.23,.49,.62),ice);
        base=mix(base,firn,.35*snow)*(1.+snow*(.093*drift.x+.065*grain.x));
        surface.y=mix(surface.y,mix(.83,.32,ice),snow);
        bump.xz+=snow*(.068*drift.yz+.052*grain.yz);
        if(modeled) {
            // Strata follow the face through ice cuts and steep firn slopes.
            vec2 section=vec2(.72*p.x-.69*p.z,p.y+.23*p.x+.18*p.z);
            vec3 layers=nativeGroundDetail(section*vec2(.22,1.)+drift.x*1.3,1.42,pixel);
            vec3 crust=nativeGroundDetail(section*vec2(.48,1.)+layers.x,.31,pixel);
            float streak=snow*(.31+.69*max(cliff,ice));
            base*=1.+streak*(.33*layers.x+.25*crust.x);
            bump+=streak*vec3(.12*layers.y,.17*layers.z+.08*crust.z,-.11*layers.y);
        }
    }
    if(green>.01) {
        vec3 leaves=nativeGroundDetail(p.xz,.73,pixel);
        base*=1.+green*.25*leaves.x;
        bump.xz+=green*.12*leaves.yz;
        if(modeled&&pixel<.64) {
            vec3 duff=nativeGroundDetail(p.xz+leaves.x*.13,1.55,pixel);
            vec3 debris=nativeGroundDetail(p.xz*vec2(.72,1.)+duff.x*.16,.18,pixel);
            float amount=green*(1.-smoothstep(.18,.64,pixel));
            float dry=smoothstep(.07,.48,duff.x+.18*debris.x);
            base*=mix(vec3(1.),vec3(1.17,.91,.71),amount*dry)
                  *(1.+amount*(.33*duff.x+.28*debris.x));
            bump.xz+=amount*(.1*duff.yz+.083*debris.yz);
        }
    }
#ifdef NATIVE_VOXEL_SURVEY_DETAIL_GLSL
    if(hasSurveyAtlas) {
        float bare=(1.-green)*(1.-snow)*(1.-rock)*(1.-sand);
        float luma=dot(base,vec3(.2126,.7152,.0722));
        float spread=max(max(base.r,base.g),base.b)-min(min(base.r,base.g),base.b);
        float pavement=bare*(1.-smoothstep(.15,.43,spread/max(.06,luma)))*smoothstep(.90,.996,grade);
        float concrete=pavement*smoothstep(.15,.34,luma);
        vec3 macroBump=bump;
        surveyRelief(p,face,pixel,rock,clamp(bare-pavement+.17*sand,0.,1.),pavement-concrete,
                     concrete,green,0.,base,surface,bump);
        if(bare>.02&&pixel<.42) {
            // The aggregate must fade before individual normals sparkle at
            // grazing angles. Retain the broader, metre-scale tonal variation.
            vec3 grain=bump-macroBump;
            bump-=grain*bare*(1.-.54*inversesqrt(1.+12.*dot(grain,grain)));
            surface.y=mix(surface.y,max(surface.y,.79),bare);
            float weight=bare*(1.-smoothstep(.12,.42,pixel));
            vec4 gravel=surveyLayer(p.xz,vec2(0,1),10.4,pixel);
            vec4 cement=surveyLayer(p.xz,vec2(1),8.5,pixel);
            vec4 grit=mix(gravel,cement,concrete);
            base*=1.+weight*clamp(grit.r*1.32,-.27,.25);
        }
        if(rock>.05&&pixel<.48) {
            // Resolve strata at an intermediate scale after the grain mip fades.
            vec3 w=pow(abs(face),vec3(4.));
            w/=max(.001,w.x+w.y+w.z);
            vec4 a=surveyLayer(p.zy+vec2(3.7,1.2),vec2(0),19.,pixel);
            vec4 b=surveyLayer(p.xy,vec2(0),16.,pixel);
            float k=rock*(1.-smoothstep(.12,.48,pixel));
            base*=1.+k*clamp(1.6*(w.x*a.r+w.z*b.r),-.46,.49);
            bump-=.46*k*(vec3(0.,a.b,a.g)*w.x+vec3(b.g,b.b,0.)*w.z);
        }
    }
#endif
    bump*=voxelFrame.groundResponse.y;
    normal=nativeUnit(normal-bump+face*dot(face,bump),face);
    meanLength=min(meanLength,1.-.04*rock*smoothstep(.10,.60,pixel));
    nativeWetShore(p,pixel,green,1.,base,surface);
    return nativeWeatherCoating(p,face,up,pixel,green,1.,vec2(0.),base,surface,normal);
}

#ifndef NATIVE_SOLID_COMPUTE
float nativeSurveyGroundMaterial(vec3 position,vec3 face,vec3 up,vec2 dx,vec2 dy,vec4 profile,
                                  uint profileVersion,vec3 viewDirection,vec3 clearance,float natural,
                                  float surfaceFootprint,vec4 standChart,
                                  inout vec3 base,inout vec3 surface,inout vec3 normal,inout float meanLength) {
    // A grazing pixel can be long along the road while still resolving
    // transverse grain. Retain one additional octave for that footprint.
    float major=max(length(dx),length(dy));
    float minor=abs(dx.x*dy.y-dx.y*dy.x)/max(.00001,major);
    float footprint=max(.50*major,sqrt(major*minor));
    vec2 chart=position.xz;
    float concrete=profile.b;
    float asphalt=(1.0-smoothstep(.12,.31,profile.a))*(1.0-concrete);
    float grass=profileVersion>=3u?profile.r:smoothstep(.55,.82,profile.a);
    vec3 block=nativeGroundDetail(chart+vec2(11.61,3.32),.52,footprint);
    vec3 chip=nativeGroundDetail(chart+vec2(3.15,9.39),.075,footprint);
    // A protected edge never gains new grass. Keep actual coverage and
    // pavement marks when transitioning to coarser survey levels.
    if(profileVersion>=4u) {
        float safe=smoothstep(.13,.47,min(clearance.x,clearance.y))*(1.-max(asphalt,concrete));
        grass=mix(grass,nativeGroundHeightBlend(grass,block.x+.48*chip.x,footprint),clamp(safe,0.,1.));
        float strength=nativeGroundHeightBlend(min(1.,abs(natural)),chip.x-.65*block.x,surfaceFootprint);
        natural=sign(natural)*strength*(1.-smoothstep(.32,.59,footprint));
    }
    float rock=max(0.0,natural)*(1.0-grass);
    float soil=max(0.0,-natural)*(1.0-.73*grass);
    asphalt*=1.0-rock;
    if(profileVersion>=3u) {
        // Ground-level sky visibility drops at a modeled wall. Apply this
        // only to indirect lighting; the live shadow handles direct sun.
        float contact=(1.0-smoothstep(.02,.66,clearance.z))*smoothstep(-.23,.02,clearance.z);
        surface.x=1.0-.26*contact*(1.0-smoothstep(.14,.60,footprint));
    }
    vec3 fine=nativeGroundDetail(chart-vec2(7.85,13.19),.018,footprint);
    float paint=asphalt*smoothstep(.31,.67,dot(base,vec3(.2126,.7152,.0722)));
    float coarse=1.0-smoothstep(.030,.095,footprint);
    vec2 bump=block.yz*(.043+.055*grass)+chip.yz*(.085+.07*asphalt+.14*grass-.047*concrete)
              +fine.yz*coarse*(.075+.11*asphalt+.09*grass-.041*concrete);
    if(voxelFrame.waterCounts.y>=2u&&footprint<.19){
        // Infill the scale gap between survey blocks and aggregate. Do not
        // bake directional lighting into the aerial colour or repaint markings.
        float exposed=(1.-grass)*(1.-paint);
        vec3 aggregate=nativeGroundDetail(chart+block.x*.052,.26,footprint);
        vec3 mineral=nativeGroundDetail(chart+aggregate.x*.018,.042,footprint);
        bump+=exposed*(.061*aggregate.yz+.043*mineral.yz);
        base*=1.+exposed*(.101*aggregate.x+.086*mineral.x);
        surface.y=clamp(surface.y+exposed*(.066*mineral.x-.055*aggregate.x),0.,1.);
    }
    bump*=1.0-.65*paint;
    if(profileVersion>=2u) {
        // Asphalt gets surface relief at a different scale from the original
        // paint and markings, which remain in the ortho albedo.
        float aggregate=(1.0-paint)*asphalt;
        vec3 fines=nativeGroundDetail(chart+vec2(.47,-.19),.009,footprint);
        bump+=aggregate*(.045*chip.yz+.10*fine.yz+.11*fines.yz);
        base*=1.+aggregate*(.14*fines.x+.055*fine.x);
        base*=1.0+aggregate*(.060*chip.x+.085*fine.x);
        if(profileVersion>=3u&&grass>.015) {
            // The near canopy has its own depth and finer lighting. On the
            // ground underneath it, and at distance, reuse the filtered
            // terrain bands so a dense field does not shade the same relief twice.
            vec3 canopy=vec3(.080*block.x+.13*chip.x,.065*block.yz+.085*chip.yz);
            if(footprint<.075)
                canopy=mix(canopy,nativeTurfCanopy(chart,face,viewDirection,voxelFrame.sunDirection.xyz,footprint),
                    1.-smoothstep(.033,.075,footprint));
            canopy+=nativeMeadowWave(chart,footprint);
            float roots=grass*(1.-smoothstep(.022,.11,footprint));
            base=mix(base,nativeGrassRoot,roots*(.45-.14*chip.x));
            bump+=grass*canopy.yz;
            base*=1.0+grass*canopy.x;
            surface.x*=1.0-grass*clamp(.056-.22*canopy.x,.014,.14);
            surface.y=mix(surface.y,.94,grass);
        } else if(grass>.01) {
            // Ground-rooted canopy across the whole grass mask. The two
            // relief bands resolve leaf mats and blade tips, then fade with
            // pixel footprint. Their gradients drive the live sun response.
            const mat2 rotation=mat2(.8,.6,-.6,.8);
            vec2 turfChart=rotation*chart;
            vec3 canopy=nativeGroundDetail(turfChart+vec2(5.81,31.47),.27,footprint);
            vec3 blades=nativeGroundDetail(turfChart-vec2(2.63,17.28),.047,footprint);
            bump+=grass*transpose(rotation)*(.13*canopy.yz+.24*blades.yz);
            float bladeTone=.26*canopy.x+.38*blades.x;
            base*=1.0+grass*(bladeTone+canopy.x*vec3(.04,.10,-.04));
            surface.x*=1.0-grass*(.055-.085*canopy.x);
            surface.y=mix(surface.y,.94,grass);
        }
    }

    // Follow the material boundary in the chart instead of inventing a
    // physical curb height from terrain samples too coarse to measure it.
    float shoulder=clamp(concrete+grass,0.0,1.0);
    vec2 variation=vec2(dFdx(shoulder),dFdy(shoulder));
    float jacobian=dx.x*dy.y-dx.y*dy.x;
    if(abs(jacobian)>1.e-9) {
        vec2 boundary=vec2(variation.x*dy.y-variation.y*dx.y,dx.x*variation.y-dy.x*variation.x)/jacobian;
        bump+=clamp(boundary*.049,vec2(-.135),vec2(.135))*(1.0-smoothstep(.16,.52,footprint));
    }
    vec3 tangentBump=vec3(bump.x,0,bump.y);
    float procedural=1.;
#ifdef NATIVE_VOXEL_SURVEY_DETAIL_GLSL
    if(profileVersion==5u) {
        surveyRelief(position,face,surfaceFootprint,rock,soil,asphalt,concrete,grass,paint,base,surface,tangentBump);
        procedural=smoothstep(.018,.079,surfaceFootprint);
        if(standChart.x>0.&&surfaceFootprint<1.25&&textureSize(emissiveMap,0).y*2==textureSize(emissiveMap,0).x*5) {
            vec2 address=position.xz*standChart.xy+standChart.zw;
            if(all(greaterThan(address,vec2(.001,.801)))&&all(lessThan(address,vec2(.999)))) {
                vec4 forest=textureLod(emissiveMap,address,0.);
                float path=smoothstep(.04,.36,min(clearance.x,clearance.y))*
                    (1.-clamp(asphalt+concrete+paint+rock,0.,1.));
                float cover=forest.r*path*(1.-smoothstep(.44,1.25,surfaceFootprint));
                if(cover>.004) {
                    vec3 pocket=nativeGroundDetail(chart,.59,footprint);
                    float edge=clamp(cover+cover*(1.-cover)*pocket.x*1.38,0.,1.);
                    vec3 pigment=mix(vec3(.088,.058,.027),vec3(.073,.041,.018),forest.b);
                    float micro=1.-smoothstep(.011,.064,surfaceFootprint);
                    vec4 duff=surveyLayer(chart,vec2(1,3),3.15,surfaceFootprint);
                    vec4 under=surveyLayer(vec2(-chart.y,chart.x)+.31,vec2(0,2),1.3,surfaceFootprint);
                    under.gb=vec2(under.b,-under.g);
                    vec4 soilBed=mix(duff,under,clamp(.19+.38*forest.b+.22*pocket.x,.08,.73));
                    // A short parallax step on the residual. Clamp grazing
                    // incidence and never offset a surveyed road or wall UV.
                    vec2 parallax=viewDirection.xz*(soilBed.r*.024*micro/max(.36,abs(viewDirection.y)));
                    vec4 top=surveyLayer(chart+parallax,vec2(1,3),3.15,surfaceFootprint);
                    soilBed=mix(soilBed,top,.42*micro);
                    float fall=clamp(.29*pocket.x+micro*1.83*soilBed.r,-.60,.78);
                    base=mix(base,mix(base,pigment,.64)*(1.+fall),edge);
                    surface.x*=1.-edge*(.19*forest.g+.15*forest.a);
                    surface.y=mix(surface.y,clamp(soilBed.a,.63,.98),edge*.77);
                    tangentBump.xz-=edge*(.11*pocket.yz+micro*.87*soilBed.gb);
                }
            }
        }
    }
#endif
    if(max(soil,rock)*procedural>.01)nativeNaturalGroundRelief(position,face,surfaceFootprint,soil*procedural,rock*procedural,chip,fine,
        base,surface,tangentBump);
    // Short, crossing fibres in the thatch between stems. Derive slopes
    // from the same height as the cavity term, with the chain rule for the
    // two anisotropic charts. Keep survey hardscape and rock untouched.
    float organic=clamp(grass+.58*soil,0.,1.)*(1.-max(rock,max(concrete,asphalt)));
    organic*=smoothstep(.03,.26,min(clearance.x,clearance.y))*(1.-smoothstep(.008,.033,surfaceFootprint));
    if(organic>.01) {
        const mat2 warp=mat2(.8,.6,-.6,.8);
        const mat2 crossWarp=mat2(-.28,.96,-.96,-.28);
        vec2 stretch=vec2(1.,.23);
        vec3 a=nativeGroundDetail(stretch*(warp*chart)+vec2(2.8,-5.),.014,surfaceFootprint);
        vec3 b=nativeGroundDetail(stretch*(crossWarp*chart),.022,surfaceFootprint);
        float mixA=smoothstep(-.26,.26,block.x+.31*chip.x);
        vec2 slope=mix(transpose(crossWarp)*(b.yz*stretch),transpose(warp)*(a.yz*stretch),mixA);
        float bed=mix(b.x,a.x,mixA);
        float recess=1.-smoothstep(-.37,.04,bed);
        tangentBump+=vec3(slope.x,0,slope.y)*(.31*organic);
        surface.x*=1.-.29*organic*recess;
        surface.y=mix(surface.y,.94,organic*recess);
        base*=1.+organic*(.43*bed+smoothstep(.19,.47,bed)*vec3(.24,.081,-.079));
    }
    // Survey charts carry centimetre detail only close to the viewer.
    // Keep metre-scale bedding on the hillside when the fine boundary
    // atlas fades. Exclude paving, wall setbacks and live grass.
    float incline=1.-clamp(dot(face,up),0.,1.);
    float flank=smoothstep(.048,.32,incline)*(1.-smoothstep(1.15,3.8,surfaceFootprint));
    flank*=smoothstep(.08,.52,min(clearance.x,clearance.y))*
           (1.-clamp(max(concrete,asphalt)+paint,0.,1.))*(1.-.94*grass);
    if(flank>.002) {
        vec3 axis=face*face;
        float ratio=axis.x/max(.0001,axis.x+axis.z);
        vec3 fold=nativeGroundDetail(position.xz,8.6,surfaceFootprint);
        float height=position.y+.97*fold.x;
        vec3 a=nativeGroundDetail(vec2(position.x*.38,height),1.62,surfaceFootprint);
        vec3 b=nativeGroundDetail(vec2(position.z*.38,height),1.62,surfaceFootprint);
        float bed=mix(a.x,b.x,ratio);
        vec3 gradient=mix(vec3(.38*a.y,a.z,0.),vec3(0.,b.z,.38*b.y),ratio);
        gradient.xz+=(.97/8.6)*gradient.y*fold.yz;
        tangentBump+=.15*flank*gradient;
        base*=1.+flank*clamp(.23*fold.x+.36*bed,-.21,.19);
        surface.x*=1.-.14*flank*smoothstep(.08,.38,-bed);
        surface.y=mix(surface.y,.79+.15*bed,.52*flank);
    }
    tangentBump*=voxelFrame.groundResponse.y;
    normal=nativeUnit(normal-tangentBump+face*dot(tangentBump,face),face);
    base*=1.0+(1.0-.84*paint)*(block.x*(.086+.125*grass)+
        chip.x*(.132+.125*grass-.044*concrete)+fine.x*(.09+.044*asphalt));
    surface.y=clamp(surface.y+chip.x*(.11+.043*asphalt)+block.x*.04,.32,1.0);
    meanLength=min(meanLength,1.0-.033*(asphalt+grass)*smoothstep(.018,.075,footprint));
    nativeWetShore(position,surfaceFootprint,grass,1.-paint,base,surface);
    return nativeWeatherCoating(position,face,up,footprint,grass,1.0,vec2(0,.30*(1.0-profile.a)),base,surface,normal);
}

#endif
#endif
