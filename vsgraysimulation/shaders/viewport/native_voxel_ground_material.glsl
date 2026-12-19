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
    vec2 bend=grassWindBend(voxelFrame.grassWind,root,.5,1.);
    // The two bands represent small fans and larger patches. Resolve lit
    // tips separately from sheltered hollows as the blade geometry recedes.
    vec3 tuft=nativeGroundDetail(root-.12*bend,.41,footprint);
    const mat2 turn=mat2(.8,-.6,.6,.8);
    vec2 centre=turn*(root-bend*(.046+.055*tuft.x));
    vec3 fans=nativeGroundDetail(centre,.137,footprint);
    float lay=length(bend)-.54*length(voxelFrame.grassWind.xy);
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

float nativeSurveyGroundMaterial(vec3 position,vec3 face,vec3 up,vec2 dx,vec2 dy,vec4 profile,
                                  uint profileVersion,vec3 viewDirection,vec3 clearance,float natural,
                                  float surfaceFootprint,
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
    }
#endif
    if(max(soil,rock)*procedural>.01)nativeNaturalGroundRelief(position,face,surfaceFootprint,soil*procedural,rock*procedural,chip,fine,
        base,surface,tangentBump);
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
