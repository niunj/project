#ifndef NATIVE_VOXEL_FACADE_GLSL
#define NATIVE_VOXEL_FACADE_GLSL

// Use existing cool, dark glazing as a mask. Do not add new openings.
float nativeGlazingMask(vec3 paint) {
    float y=dot(paint,vec3(.2126,.7152,.0722));
    float cool=(paint.b-paint.r)/max(.018,y);
    return (1.-smoothstep(.135,.245,y))*smoothstep(.15,.39,cool);
}

// Spatially filtered relief attached to the wall, in local metres. The
// secondary plane represents an inferred blind behind the glazing, not
// a transmissive opening into the physics/measurement model.
vec3 nativeFacadeSlope(sampler2D atlas,vec2 uv,vec2 dx,vec2 dy,vec2 axis) {
    float span=clamp(.70/max(.01,length(axis*textureSize(atlas,0))),1.,3.);
    vec2 delta=axis*span;
    return (textureGrad(atlas,uv+delta,dx,dy).rgb-textureGrad(atlas,uv-delta,dx,dy).rgb)*(.5/span);
}

void nativeFacade(vec3 point,vec3 up,vec3 face,vec3 view,vec2 heights,float pixel,
                  vec3 paintDx,vec3 paintDy,vec3 dx,vec3 dy,
                  inout vec3 paint,inout vec3 orm,inout vec3 n,inout float spec) {
    float detail=1.-smoothstep(.072,.26,pixel);
    if(detail<=0.)return;
    float slope=dot(face,up);
    vec3 side=nativeUnit(cross(up,face),vec3(1,0,0));
    vec3 vertical=nativeUnit(cross(face,side),up);
    vec2 uv=vec2(dot(point,side),dot(point,vertical));
    vec3 grain=nativeGroundDetail(uv,.11,pixel);
    vec3 finish=nativeGroundDetail(uv,.036,pixel);
    vec3 weather=nativeGroundDetail(uv,.78,pixel);
    // Screen-space height gradient mapped back to the actual face. Extract
    // ridges from the cladding texture so the normal follows its orientation.
    vec3 gx=cross(dy,face),gy=cross(face,dx);
    float det=dot(dx,gx);
    vec3 relief=vec3(0);
    if(abs(det)>1.e-11&&max(length(dx),length(dy))<max(.08,3.*pixel)) {
        vec3 lum=vec3(.2126,.7152,.0722);
        relief=clamp(.033*(gx*dot(paintDx,lum)+gy*dot(paintDy,lum))/det,vec3(-.16),vec3(.16));
    }
    vec2 bump=.048*grain.yz+.034*finish.yz;
    if(abs(slope)>.62) {
        // Roof imagery already contains the roof structure. Small-scale
        // roughness and relief fade before the survey footprint dominates.
        n=nativeUnit(n-detail*(.42*relief+.45*(side*bump.x+vertical*bump.y)),face);
        orm.y=mix(orm.y,.61+.12*weather.x,.52*detail);
        return;
    }
    float glazing=nativeGlazingMask(paint)*detail;
    float altitude=point.y;
    float grade=max(0.,altitude-heights.x);
    float base=1.-smoothstep(.13,.56,grade+.08*weather.x);
    float eave=1.-smoothstep(.03,.52,max(0.,heights.y-altitude));
    float trim=smoothstep(.41,.66,dot(paint,vec3(.25,.6,.15)));
    float wall=detail*(1.-glazing);
    if(voxelFrame.waterCounts.y>=2u&&wall>.01){
        vec3 plaster=nativeGroundDetail(uv+weather.x*.029,.24,pixel);
        vec3 streak=nativeGroundDetail(uv*vec2(1.,.28)+plaster.x*.014,.084,pixel);
        float feature=wall*(1.-.75*trim);
        bump+=feature*(.044*plaster.yz+.026*streak.yz*vec2(1.,.28));
        paint*=1.+feature*(.073*plaster.x+.041*streak.x);
        orm.y=clamp(orm.y+feature*(.067*plaster.x-.052*streak.x),0.,1.);
    }
    float joint=(1.-smoothstep(.007,.024+pixel,abs(grade-.265)))*(.03/(.03+pixel));
    // The atlas contains both vertical and horizontal cladding. Follow
    // its actual seams, including the underside of a trim, instead of
    // projecting a repeated row of boards through windows and corners.
    float verticalGradient=dot(relief,vertical);
    float underLip=smoothstep(.024,.155,max(0.,verticalGradient));
    float exposed=smoothstep(.008,.14,max(0.,-verticalGradient));
    float seam=smoothstep(.022,.19,length(relief));
    float chalk=.058*grain.x+.035*finish.x+.064*weather.x;
    float rain=clamp(voxelFrame.metrics.z,0.,1.);
    float runoff=nativeGroundDetail(vec2(uv.x,grade*.115),.18,pixel).x;
    float splash=(1.-smoothstep(.08,.87,grade+.17*runoff))*(.38+.62*rain);
    float patina=chalk-.12*base-.10*joint-.09*eave-.12*splash+.12*runoff*splash;
    paint*=1.+wall*(patina-.076*underLip+.047*exposed);
    orm.x*=1.-wall*(.16*base+.23*eave+.085*underLip);
    orm.y=mix(orm.y,clamp(.71+.10*weather.x+.11*base-.18*trim-.16*rain*splash,.40,.91),wall*.64);
    n=nativeUnit(n-wall*(relief*(1.+.24*seam)+side*bump.x+vertical*(bump.y+.09*joint)),face);
    if(glazing>.001) {
        vec2 sight=vec2(dot(view,side),dot(view,vertical))/max(.36,dot(view,face));
        // Slats sit near the pane. The fabric and shaded recess are
        // farther back and shift by a different amount at grazing angles.
        vec2 nearPane=uv-.095*sight;
        vec2 room=uv-.43*sight;
        float projected=pixel*(1.+.42*length(sight));
        vec3 panel=nativeGroundDetail(room,.81,projected);
        float folds=cos(room.x*28.+panel.x*1.6)*(1.-smoothstep(.035,.103,projected));
        float slats=sin(nearPane.y*49.+.14*sin(nearPane.x*3.));
        slats*=1.-smoothstep(.026,.066,projected);
        float fabricMask=smoothstep(-.19,.21,.45*cos(room.x*3.13)+.72*panel.x);
        float recess=smoothstep(.0,.74,grade)*(1.-.55*eave);
        vec3 fabric=vec3(.27,.256,.227)*(.81+.19*folds);
        vec3 rear=mix(vec3(.025,.047,.062),fabric,fabricMask);
        vec3 interior=mix(rear,vec3(.16,.164,.149),.27+.22*slats)*recess;
        float bevel=smoothstep(.03,.16,length(relief));
        paint=mix(paint,(.80*interior+.20*paint)*(1.-.40*bevel),glazing);
        orm.y=mix(orm.y,.156+.055*weather.x+.12*bevel,glazing);
        orm.z*=1.-glazing;
        spec=mix(spec,.84,glazing);
        n=nativeUnit(mix(n,face,glazing),face);
    }
}

// Relief is generated from survey charts. Pane-space coordinates keep
// inferred recesses behind their own frame instead of leaking across it.
void nativeReliefFinish(float type,vec3 local,vec3 p,vec3 up,vec3 face,vec3 eye,
                        float footprint,inout vec3 paint,inout vec3 orm,inout vec3 n,inout float spec) {
    vec3 side=nativeUnit(cross(up,face),vec3(1,0,0));
    vec3 vertical=nativeUnit(cross(face,side),up);
    float w=1.-smoothstep(.064,.22,footprint);
    vec2 uv=vec2(dot(p,side),dot(p,vertical));
    if(type==1.) {
        float cavity=1.-smoothstep(.10,.46+footprint,local.z);
        orm.x*=1.-.26*cavity;
        if(w<=0.)return;
        vec3 grain=nativeGroundDetail(uv*vec2(.55,1.),.093,footprint);
        vec3 rough=nativeGroundDetail(uv,.031,footprint);
        // Filter a narrow lap joint by its projected width. The profile
        // is anchored to height (continuous through corners) and fades
        // before a course becomes a two-pixel stripe.
        float facing=1.-smoothstep(.05,.34,abs(dot(face,up)));
        float resolved=facing*(1.-smoothstep(.042,.101,footprint));
        float course=fract(dot(p,up)/.196);
        float radius=max(.006,.55*footprint)/.196;
        float seam=min(course,1.-course);
        float groove=(1.-smoothstep(.0,radius+.043,seam))*.043/(.043+radius);
        float bevel=cos(6.2831853*(course-.12));
        vec2 slope=.055*grain.yz+.036*rough.yz;
        slope.y+=resolved*(.043*bevel-.082*groove);
        paint*=1.+resolved*(.018*bevel-.34*groove);
        orm.x*=1.-.29*resolved*groove;
        n=nativeUnit(n-w*(side*slope.x+vertical*slope.y),face);
        orm.y=clamp(orm.y+w*(.068*grain.x+.047*rough.x),.44,.98);
        paint*=1.+w*(.042*grain.x+.024*rough.x);
        return;
    }
    // A surveyed opening has no measured interior. Reconstruct a shallow
    // reveal in its own UV frame. Intersect the four sides before the backing
    // so grazing rays cannot sample a curtain through the neighbouring wall.
    if(w<=0.)return;
    vec2 pane=clamp(local.xy,vec2(0),vec2(1));
    vec2 slope=vec2(dot(eye,side),dot(eye,vertical))/max(.12,abs(dot(eye,face)));
    vec2 sideExit=mix(1.-pane,pane,greaterThan(slope,vec2(0)))/max(abs(slope),vec2(.0001));
    float exitZ=min(sideExit.x,sideExit.y);
    float aperture=smoothstep(.015,.19+footprint,exitZ);
    float z=min(exitZ,.36);
    vec2 behind=pane-z*slope;
    // Filter fabric pleats and slats before they become subpixel. Use the
    // same blind height across the window so it does not swim in motion.
    // No camera- or time-dependent noise: both triangles see the same
    // room, and the silhouette remains determined by the actual reveal.
    float room=floor(local.z+.5);
    vec3 style=fract((room+.5)*vec3(.618034,.414214,.754878));
    float phase=behind.x*(26.+11.*style.z)+1.2*sin(behind.x*6.)+style.y*3.;
    float folds=cos(phase)*(1.-smoothstep(.041,.12,footprint));
    float opening=.065+.25*style.y;
    float gap=1.-smoothstep(opening,opening+.052+footprint,abs(behind.x-.47-.06*style.z)+.012*folds);
    vec3 fabric=mix(vec3(.385,.407,.411),vec3(.455,.379,.290),style.z)*(.83+.17*folds);
    vec3 interior=mix(fabric,vec3(.053,.064,.072),gap);
    float blindHeight=.22+.86*style.x;
    float blindY=pane.y-.068*slope.y;
    float slats=cos(blindY*58.)*(1.-smoothstep(.019,.062,footprint));
    float shade=smoothstep(blindHeight-footprint,blindHeight+.015+footprint,blindY);
    interior=mix(interior,vec3(.39,.397,.376)*(.76+.24*slats),shade);
    vec3 reveal=vec3(.137,.123,.107)*mix(.61,1.,step(sideExit.x,sideExit.y));
    vec3 lining=mix(reveal,interior,aperture);
    float rim=min(min(pane.x,1.-pane.x),min(pane.y,1.-pane.y));
    float contact=mix(.44,1.,smoothstep(.0,.067+footprint,rim));
    paint=mix(paint,mix(lining,paint,.23)*contact,w);
    orm.y=mix(orm.y,.18+.076*style.y,w);
    orm.z=0.;
    spec=mix(spec,.73,w);
}
#endif
