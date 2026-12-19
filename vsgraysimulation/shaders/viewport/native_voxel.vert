#version 450
#extension GL_GOOGLE_include_directive : require
#include "native_voxel.glsl"

layout(constant_id=0) const uint nativeDrawMode=0;
mat4 drawPose;
layout(push_constant) uniform NativeProjection {mat4 clip;} shadowPage;
layout(location=0) in vec3 vertexPosition;
layout(location=1) in vec3 vertexNormal;
layout(location=2) in vec2 vertexUv;
layout(location=0) out vec3 worldPosition;
layout(location=1) out vec3 worldNormal;
layout(location=2) out vec2 texcoord;
layout(location=3) out vec4 previousClip;
layout(location=4) flat out uint drawIndex;
layout(location=5) out vec3 canopyLight;
layout(set=1,binding=1) uniform sampler2D vegetationMap;
layout(set=1,binding=2) uniform sampler2D groundBoundaryMap;

#include "native_voxel_meadow.glsl"

vec4 plantPose(vec4 local,vec4 wind) {
    // The same continuous field drives the trunk, fork and leaf attachment
    // on both sides of each joint. Only the terminal leaf has flutter.
    vec3 root=drawPose[3].xyz;
    vec3 size=vec3(drawPose[0].x,drawPose[1].y,drawPose[2].z);
    vec4 profile=voxelFrame.draws[drawIndex].vegetationUv;
    if(profile.x==-7.) {
        // Rotate the rest chord about its fixed foot. Both edges share the
        // same chord and preserve their separation even in a strong gust.
        vec3 lever=vertexNormal;
        float t=vertexUv.y;
        vec2 p=local.xz+root.xz-lever.xz;
        float age=abs(vertexUv.x)-1.;
        // Offset by a stable per-blade attribute, never by the camera pixel.
        float offset=fract(17.51*age)*.34;
        float retreat=smoothstep(offset,offset+.66,voxelFrame.draws[drawIndex].surface.z);
        local.xyz-=lever*retreat;
        lever*=1.-retreat;
        vec2 tilt=grassWindBend(wind,p,age,t*(1.14-.47*age));
        float a=min(.94,length(tilt));
        if(a>.00001) {
            vec2 dir=normalize(tilt);
            float parallel=dot(dir,lever.xz);
            // Keep already lodged culms above their resting ground plane.
            a=min(a,max(.0,atan(lever.y,max(.0001,parallel))-.13));
            float c=cos(a),s=sin(a);
            local.xz+=dir*((c-1.)*parallel+s*lever.y);
            local.y+=(c-1.)*lever.y-s*parallel;
        }
        return local;
    }
    if(profile.x==-5.) {
        float t=clamp(length(vertexNormal)*2.-1.,0.,1.);
        vec2 p=local.xz+root.xz;
        vec2 bend=grassWindBend(wind,p,.45,profile.w*t*t);
        local.xz+=bend;
        local.y-=dot(bend,bend)*1.9;
        return local;
    }
    if(profile.x<0.)
        local.y+=profile.y*smoothstep(0.,.31,local.y)*(1.-smoothstep(.36,1.,local.y));
    float y=max(0.,local.y);
    float phase=dot(root.xz,vec2(.137,-.231));
    float gust=.61+.31*sin(phase-wind.z)+.15*sin(phase*2.2+wind.w);
    vec2 q=local.xz*size.xz;
    float branch=.36*sin(dot(q,vec2(1.2,-.72))+wind.z+phase);
    float tint=floor(vertexUv.x*.5)/127.;
    float flutter=vertexUv.y*sin(wind.w+phase+dot(q,vec2(3.1,2.72))+tint*6.28);
    if(profile.x<0.) {
        // Vary the terminal flutter in rest space. Authoring seams must
        // never split a twig or detach a leaf from the shoot as it bends.
        flutter=smoothstep(.2,.76,y)*sin(wind.w+phase+dot(q,vec2(4.1,3.7))+y*size.y*4.);
    }
    wind.xy*=profile.w;
    vec2 across=vec2(-wind.y,wind.x);
    vec2 shift=(wind.xy*gust+across*branch)*y*y*min(size.y*.057,.68)
               +(wind.xy*.024+across*.017)*flutter;
    local.xz+=shift/size.xz;
    local.y-=(.32*dot(shift,shift)/max(.4,y*size.y)+length(wind.xy)*.017*flutter)/size.y;
    return local;
}

uint vegetationSeed(uvec2 point) {
    uint h=point.x*0x9e3779b9u+point.y*0x85ebca6bu;
    h=(h^(h>>16))*0x7feb352du;
    h=(h^(h>>15))*0x846ca68bu;
    return h^(h>>16);
}

float vegetationGroundY(vec2 packed) {
    return dot(packed,vec2(65280,255))/65535.0;
}

float vegetationClearance(vec2 uv) {
    vec3 clearance=nativeGroundClearance(textureLod(groundBoundaryMap,uv,0.0).rgb);
    return min(clearance.x,clearance.y);
}

float vegetationTuft(vec2 point) {
    ivec2 cell=ivec2(floor(point));
    vec2 blend=smoothstep(0.0,1.0,fract(point));
    float a=unpackUnorm4x8(vegetationSeed(uvec2(cell))).x;
    float b=unpackUnorm4x8(vegetationSeed(uvec2(cell+ivec2(1,0)))).x;
    float c=unpackUnorm4x8(vegetationSeed(uvec2(cell+ivec2(0,1)))).x;
    float d=unpackUnorm4x8(vegetationSeed(uvec2(cell+ivec2(1,1)))).x;
    return mix(mix(a,b,blend.x),mix(c,d,blend.x),blend.y);
}

vec2 vegetationGradient(NativeVoxelDraw material,vec2 uv,float ground) {
    vec2 span=vec2(drawPose[0].x,drawPose[2].z);
    vec2 pixelM=span/(material.vegetationUv.zw*vec2(textureSize(vegetationMap,0)));
    vec2 neighbor=vec2(
        vegetationGroundY(textureLodOffset(vegetationMap,uv,0.0,ivec2(1,0)).rg),
        vegetationGroundY(textureLodOffset(vegetationMap,uv,0.0,ivec2(0,1)).rg));
    return clamp((neighbor-ground)*drawPose[1].y/max(pixelM,vec2(.02)),vec2(-1.3),vec2(1.3));
}

vec3 grassBladePosition(vec2 root,float rootY,vec2 horizontal,float height,
                        vec2 gradient,float t,float reach) {
    if(reach<1.0)horizontal*=min(1.0,reach/max(.001,length(horizontal)));
    float rootSlope=clamp(dot(gradient,horizontal),-.085,.085)*(1.0-.69*t);
    return vec3(root.x+horizontal.x/drawPose[0].x,
        rootY+(height+rootSlope-.021)/drawPose[1].y,
        root.y+horizontal.y/drawPose[2].z);
}

// The opaque crown and its protruding shoots share one envelope.
// Neither object changes the terrain support used by the simulation.
float shrubEnvelope(vec2 root,float height,float coverage) {
    float edge=smoothstep(.14,.81,coverage)*smoothstep(.52,1.20,height);
    float branch=vegetationTuft(root*1.53+vec2(9.5,-5.3))-.5;
    float spray=vegetationTuft(root*4.72+vec2(.9,2.4))-.5;
    return edge*(.703*height+min(height,1.8)*(.28*branch+.145*spray));
}

void drawVegetation(NativeVoxelDraw material) {
    // Every captured view shares the same world roots and random numbers.
    // Lower tiers keep a subset of the exact same lattice samples.
    vec2 root=vertexPosition.xz;
    vec4 rootWorld=drawPose*vec4(root.x,0.0,root.y,1.0);
    if(nativeDrawMode!=nativeGrassBladeMode) {
        bool turf=vertexNormal.z<-1.5;
        float stratum=vertexNormal.x;
        texcoord=material.vegetationUv.xy+root*material.vegetationUv.zw;
        vec4 field=textureLod(vegetationMap,texcoord,0.0);
        float support=vegetationGroundY(field.rg);
        rootWorld=drawPose*vec4(root.x,support,root.y,1.0);
        float fade=1.0-smoothstep(turf?44.0:52.0,turf?80.0:72.0,distance(voxelFrame.eye.xyz,rootWorld.xyz));
        if((material.flags.w&nativeGroundBoundaryFlag)!=0u)
            fade*=smoothstep(.05,.33,vegetationClearance(texcoord));
        if(!turf&&(material.flags.w&16384u)!=0u)
            fade*=smoothstep(24.,37.,distance(voxelFrame.eye.xyz,rootWorld.xyz));
        float height=field.a*5.0;
        float top=turf?0.:shrubEnvelope(rootWorld.xz,height,field.b)*fade*stratum/.80;
        if(turf) {
            vec2 groundChart=rootWorld.xz;
            // Continuous, world-seeded tufts. A sinusoidal canopy produced
            // recognizable rows under grazing light, even on undisturbed grass.
            vec2 rotated=mat2(.82,.57,-.57,.82)*groundChart;
            float tuft=vegetationTuft(rotated*1.95+vec2(2.5,11.0))-.5;
            float cover=smoothstep(.36,.94,field.b)*(1.0-smoothstep(.55,.78,height));
            float cushion=vegetationTuft(rotated*4.1+vec2(.7,-4.3))-.5;
            float distant=smoothstep(3.,18.,distance(voxelFrame.eye.xyz,rootWorld.xyz));
            // Tips emerge from the low mat as individual stems recede.
            // Separate world heights preserve silhouette and view parallax.
            float tuftHeight=height*(.40+.54*distant)*(.98+.37*tuft+.25*cushion);
            top=min(.29,max(.009,tuftHeight))*stratum*cover*fade;
        }
        // Moving the surface normal alone makes the crown swim. Keep the
        // atlas fixed to the root and project both phases for motion vectors.
        vec4 local=vec4(root.x,support+top/drawPose[1].y,root.y,1.0);
        vec4 previous=local;
        if(top>.001) {
            float compliance=turf?top*(.15+.55*stratum):min(.12,top*.067);
            vec2 span=vec2(drawPose[0].x,drawPose[2].z);
            vec2 now=grassWindBend(voxelFrame.grassWind,rootWorld.xz,.5,compliance);
            vec2 old=grassWindBend(voxelFrame.previousGrassWind,rootWorld.xz,.5,compliance);
            local.xz+=now/span;
            previous.xz+=old/span;
            if(turf) {
                local.y-=.33*length(now)/drawPose[1].y;
                previous.y-=.33*length(old)/drawPose[1].y;
            }
        }
        vec4 world=drawPose*local;
        gl_Position=voxelFrame.cameraClip*world;
        worldPosition=world.xyz;
        worldNormal=vec3(0,1,0);
        previousClip=material.previousClip*previous;
        canopyLight=vec3(vertexNormal.z,fade,stratum);
        return;
    }
    uint hash=vegetationSeed(uvec2(ivec2(floor(rootWorld.xz*64.0))));
    uint bladeVariant=uint(vertexNormal.z);
    bool spray=bladeVariant>=16u;
    bool tuftLeaf=bladeVariant!=0u;
    vec4 tuft=unpackUnorm4x8(hash);
    vec4 random=tuftLeaf?unpackUnorm4x8(vegetationSeed(uvec2(hash,bladeVariant*0x1dd1u))):tuft;
    float angle=6.2831853*tuft.z;
    if(tuftLeaf)angle+=2.399963*float(bladeVariant)+.66*(random.z-.5);
    vec2 along=vec2(cos(angle),sin(angle)), across=vec2(-along.y,along.x);
    bool satellite=bladeVariant>=4u;
    vec2 centre=tuft.xy;
    if(satellite)centre=fract(centre+vec2(.42,.55)+.24*(tuft.zw-.5));
    root+=((centre-.5)*.78+along*mix(.025,.105,random.y))/(spray?48.:64.);
    texcoord=material.vegetationUv.xy+root*material.vegetationUv.zw;
    vec4 field=textureLod(vegetationMap,texcoord,0.0);
    float rootY=vegetationGroundY(field.rg);
    rootWorld=drawPose*vec4(root.x,rootY,root.y,1.0);
    float distanceM=distance(voxelFrame.eye.xyz,rootWorld.xyz);
    float fade=1.0-smoothstep(33.0,57.0,distanceM);
    if(spray)fade=(1.-smoothstep(31.,48.,distanceM))*smoothstep(.146,.23,field.a);
    else if(tuftLeaf) {
        bool skeleton=bladeVariant==1u||bladeVariant==4u;
        // The three members of the fan share their cohort lifetime.
        // Keep curved tips and lateral spread, even on the coarsest grid.
        if(!skeleton)fade*=1.-smoothstep(4.7,7.,distanceM);
    }
    if(vertexNormal.y<.5)fade*=1.0-smoothstep(7.0,14.0,distanceM);
    if(vertexNormal.y>.5&&vertexNormal.y<1.5)fade*=1.0-smoothstep(14.0,23.0,distanceM);
    if((material.flags.w&16384u)!=0u&&field.a>.146)
        fade*=smoothstep(24.,37.,distanceM);
    bool hasBoundary=(material.flags.w&nativeGroundBoundaryFlag)!=0u;
    float clearance=hasBoundary?vegetationClearance(texcoord):1.6;
    if(hasBoundary)fade*=smoothstep(.06,.35,clearance);
    float threshold=.012+.962*random.w;
    if(field.b*fade<=threshold) {
        gl_Position=vec4(0.0,0.0,-2.0,1.0);
        return;
    }

    // Collapse each surviving fan continuously before the next grid
    // drops it. The root lattice and wall clearance stay in world space.
    float retention=smoothstep(0.0,min(.095,max(.001,field.b-threshold)),field.b*fade-threshold);
    float targetHeight=field.a*5.0;
    if(spray) {
        float top=shrubEnvelope(rootWorld.xz,targetHeight,field.b);
        float t=vertexPosition.y;
        float lengthM=retention*mix(.098,.245,random.x);
        float widthM=retention*mix(.030,.074,random.y)*(.45+.55*sin(3.14159*t));
        vec2 spread=along*lengthM*t+across*vertexNormal.x*widthM;
        float lift=top+lengthM*(t*(1.42-.72*t)+.52*tuft.z-.46);
        float reach=max(.0,clearance-.14);
        float bend=min(.09,top*.045);
        vec2 now=grassWindBend(voxelFrame.grassWind,rootWorld.xz,.5,bend+lengthM*t*.21);
        vec2 old=grassWindBend(voxelFrame.previousGrassWind,rootWorld.xz,.5,bend+lengthM*t*.21);
        vec3 local=grassBladePosition(root,rootY,spread+now,lift,vec2(0),t,reach);
        vec3 prior=grassBladePosition(root,rootY,spread+old,lift,vec2(0),t,reach);
        vec4 world=drawPose*vec4(local,1.);
        gl_Position=voxelFrame.cameraClip*world;
        worldPosition=world.xyz;
        worldNormal=normalize(vec3(-along.x,.65+t,-along.y)+.43*vertexNormal.x*vec3(across.x,0,across.y));
        previousClip=material.previousClip*vec4(prior,1.);
        canopyLight=vec3(.72*t,random.z,-.18-.19*t);
        return;
    }
    float wild=smoothstep(.18,.40,targetHeight);
    float woody=smoothstep(.59,.91,targetHeight);
    vec2 gradient=woody<.75&&distanceM<24.0?
        vegetationGradient(material,texcoord,rootY)*(1.0-smoothstep(19.0,24.0,distanceM)):vec2(0);
    float hillside=smoothstep(.17,.87,length(gradient));
    vec2 downhill=-gradient/max(.22,length(gradient));
    float t=vertexPosition.y;
    float lodWidth=(1.0+.9*smoothstep(8.0,23.0,distanceM))*(1.0-.16*hillside);
    float height=max(.055,targetHeight)*mix(.61,1.18,random.x);
    if(tuftLeaf) {
        float vigour=mix(.87,1.49,satellite?tuft.z:tuft.w);
        height=max(.047,targetHeight*vigour*mix(.70,1.25,random.x));
    }
    // A disappearing blade sinks into its parent turf without moving
    // the root. Retain the woody envelope of authored shrub patches.
    height*=mix(.48+.52*retention,1.,woody);
    // The large vegetation cells contain short leaf fans at varying heights
    // in the observed envelope, while grass grows from the ground sample.
    float fork=woody*height*mix(.07,.85,random.y);
    float blade=mix(height,clamp(.05+.12*random.x+.055*height,.07,.33),woody);
    float width=lodWidth*mix(.005,.014,random.y)*mix(1.0,1.40,wild);
    if(tuftLeaf)width=lodWidth*mix(.005,.012,random.y)*mix(1.,1.29,wild);
    width*=mix(.18,1.,smoothstep(1.8,12.,distanceM));
    width=mix(width,.035+.070*random.z,woody)*retention;
    float taper=t<.01?mix(.85,.28,woody):t<.90?mix(.54,1.0,woody):0.0;
    if(tuftLeaf)taper=mix((.72+1.16*t)*(1.0-t),taper,woody);
    float curl=blade*mix(.27,.92,random.y);
    vec2 bend=along*(curl*t*t+woody*.24*t+woody*.11*random.z);
    // Turn the ribbon progressively up the tip and vary tip droop
    // independently of the random colour. Reuse the same curve in history.
    vec2 ribbon=normalize(across+along*((random.w-.5)*1.6*t));
    vec2 horizontal=bend+ribbon*vertexNormal.x*width*taper+
        downhill*(.32*hillside*blade*t*t*(1.0-woody));
    float nearLeaf=1.0-smoothstep(7.0,18.0,distanceM);
    // Shrubs move as groups around their attachment. Keep the same
    // response for current and previous clips, including the clearance cap.
    float sway=mix(max(nearLeaf,.62*(1.-smoothstep(26.,57.,distanceM))),1.-smoothstep(14.,39.,distanceM),woody);
    float flexibility=sway*blade*mix(.58,1.06,random.x)*mix(1.,.38,woody);
    float reach=hasBoundary?max(0.0,clearance-.15):1.6;
    vec2 wind=vec2(0),oldWind=vec2(0);
    if(flexibility>.001&&t>.0) {
        wind=grassWindBend(voxelFrame.grassWind,rootWorld.xz,random.w,flexibility);
        oldWind=grassWindBend(voxelFrame.previousGrassWind,rootWorld.xz,random.w,flexibility);
    }
    // The same wall clearance caps sway in both frames. The tip lowers
    // during flex, the root keeps its soil position and wind eases into LOD.
    float rise=fork+blade*t-blade*(1.-woody)*(.05+.27*random.y)*t*t*t;
    float shorten=.24*t*t/max(blade,.04);
    vec3 local=grassBladePosition(root,rootY,horizontal+wind*t*t,
        rise-shorten*dot(wind,wind),gradient,t,reach);
    vec4 world=drawPose*vec4(local,1.0);
    gl_Position=voxelFrame.cameraClip*world;
    worldPosition=world.xyz;
    vec2 leafNormal=along*(1.0-.53*t)-.24*gradient*(1.0-woody);
    vec3 softNormal=vec3(leafNormal.x,.68+.45*t,leafNormal.y);
    vec2 tangent=(curl*along+wind)*2.0*t;
    vec3 leafFace=cross(vec3(tangent.x,blade,tangent.y),vec3(ribbon.x,0,ribbon.y));
    worldNormal=nativeUnit(mix(softNormal,nativeUnit(leafFace,softNormal),.47*nearLeaf*(1.0-woody)),vec3(0,1,0));
    vec3 oldLocal=grassBladePosition(root,rootY,horizontal+oldWind*t*t,
        rise-shorten*dot(oldWind,oldWind),gradient,t,reach);
    previousClip=material.previousClip*vec4(oldLocal,1.0);
    float thickness=mix(.15,.41,t)*mix(.84,1.13,abs(vertexNormal.x));
    canopyLight=vec3(t,random.z,sway*mix(1.,.68,woody)*thickness);
}

void main() {
    canopyLight=vec3(0);
    if(nativeDrawMode==1u || (nativeDrawMode>=4u&&nativeDrawMode!=nativeGrassBladeMode)) {
        vec2 ndc=vec2(float((gl_VertexIndex << 1) & 2),float(gl_VertexIndex & 2))*2.0-1.0;
        // The zero-filled sky binding selects the original full-screen triangle.
        if((nativeDrawMode==7u||nativeDrawMode==13u)&&vertexPosition.z>0.) {
            const vec2 corners[6]=vec2[](vec2(0,0),vec2(1,0),vec2(0,1),vec2(0,1),vec2(1,0),vec2(1,1));
            vec2 pixel=vertexPosition.xy+vertexPosition.z*corners[gl_VertexIndex];
            ndc=pixel*(2.*voxelFrame.metrics.xy)-1.;
        }
        gl_Position=vec4(ndc,0.0,1.0);
        vec4 farPoint=voxelFrame.inverseClip*gl_Position;
        worldPosition=farPoint.xyz-voxelFrame.eye.xyz*farPoint.w;
        worldNormal=vec3(0,1,0);
        texcoord=vec2(0);
        previousClip=vec4(0);
        drawIndex=0;
        return;
    }
    drawIndex=uint(gl_InstanceIndex);
    drawPose=voxelFrame.draws[drawIndex].pose;
    if((voxelFrame.draws[drawIndex].flags.w&256u)!=0u) {
        drawVegetation(voxelFrame.draws[drawIndex]);
        return;
    }

    bool wood=(voxelFrame.draws[drawIndex].flags.w&4096u)!=0u;
    vec4 rest=vec4(vertexPosition,1.0);
    bool sways=wood&&voxelFrame.draws[drawIndex].vegetationUv.w>0.;
    vec4 local=sways?plantPose(rest,voxelFrame.grassWind):rest;
    if(wood)canopyLight=vec3(vertexPosition.y,length(vertexPosition.xz),
        vertexUv.x<0.?-1.:floor(vertexUv.x*.5)/127.);
    vec4 world=drawPose*local;
    gl_Position=nativeDrawMode==2u?shadowPage.clip*world:voxelFrame.cameraClip*world;
    worldPosition=world.xyz;
    mat3 basis=mat3(drawPose);
    mat3 cofactor=mat3(cross(basis[1],basis[2]),cross(basis[2],basis[0]),cross(basis[0],basis[1]));
    worldNormal=nativeUnit(cofactor*vertexNormal*(dot(basis[0],cofactor[0])<0.0 ? -1.0 : 1.0),vec3(0,1,0));
    texcoord=vertexUv;
    if(wood&&!sways) {
        canopyLight.z=floor(vertexUv.x*.5);
        texcoord.x=mod(vertexUv.x,2.);
        if(canopyLight.z<.5){
            canopyLight.x=vertexUv.y;
            texcoord=vertexPosition.xz*.72;
        }
    }
    if(wood&&voxelFrame.draws[drawIndex].vegetationUv.x<0.) {
        canopyLight.y=clamp(2.*length(vertexNormal)-1.,0.,1.);
        canopyLight.z=voxelFrame.draws[drawIndex].vegetationUv.x< -1.5?1.:-1.;
        if(voxelFrame.draws[drawIndex].vegetationUv.x==-5.)canopyLight.x=canopyLight.y;
    } else if(wood&&sways){
        // UV on the undeformed cylinder and signed blade width stay
        // attached to the plant during bending, including the shadow pass.
        texcoord=vertexUv.x<0.?vec2(-1.-vertexUv.x,-vertexPosition.y*drawPose[1].y*.79):
            vec2(mod(vertexUv.x,2.),vertexUv.y);
    }
    if(wood&&voxelFrame.draws[drawIndex].vegetationUv.x==-7.) {
        float t=vertexUv.y;
        vec3 bent=local.xyz-rest.xyz+vertexNormal;
        worldNormal=nativeUnit(vec3(-bent.x,.025+.56*length(bent.xz),-bent.z),vec3(0,1,0));
        texcoord=vec2(t>=1.?0.:sign(vertexUv.x),abs(vertexUv.x)-1.);
        canopyLight=vec3(t,.27+.73*t,1.);
    }
    previousClip=voxelFrame.draws[drawIndex].previousClip*(sways?plantPose(rest,voxelFrame.previousGrassWind):local);
}
