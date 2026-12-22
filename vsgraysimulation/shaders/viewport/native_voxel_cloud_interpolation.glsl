// Rejection categories are only consumed by the optional GPU profiler.
uint reason;
bool refineRay(uint cause) {reason=cause;return false;}

#ifdef NATIVE_CLOUD_TEST_LAYER_FLOOR
// Evaluate the conservative cloud floor in homogeneous coordinates. A
// positive reverse depth is required: the sky has no opaque endpoint.
bool belowCloudFloor(ivec2 pixel,float depth) {
    vec2 ndc=2.0*(vec2(pixel)+.5)*voxelFrame.metrics.xy-1.0;
    vec4 p=voxelFrame.inverseClip*vec4(ndc,depth,1.);
    vec3 offset=p.xyz-p.w*voxelFrame.cloudOrigin.xyz;
    return depth>0.0 && p.w>1.e-9 &&
        dot(offset,voxelFrame.cloudUp.xyz)<(voxelFrame.cloudSun.w-4.0)*p.w;
}
#endif

// Interpolate occupied layers only when optical depth and motion agree.
bool nativeCloudGuide(ivec2 pixel,ivec2 size,out vec4 color,out vec4 motion) {
    ivec2 last=size-1;
    int stride=int(voxelFrame.cloudHistorySampling.z);
    ivec2 cell=min(pixel/stride,textureSize(guideRadiance,0)-2);
    ivec2 lower=cell*stride;
    ivec2 upper=min(last,lower+stride);
    vec2 weight=vec2(pixel-lower)/vec2(upper-lower);
    vec4 colors[4],motions[4];
    float here=texelFetch(opaqueDepth,pixel,0).r;
#ifdef NATIVE_CLOUD_TEST_LAYER_FLOOR
    bool beyondLayer=belowCloudFloor(pixel,here);
#endif
    float nearestSurface=here;
    bool endpointVaries=false;
    vec4 cmin=vec4(65504.0),cmax=vec4(0);
    float minDepth=65504.0,maxDepth=0.0,minOldDepth=65504.0,maxOldDepth=0.0;
    for(int i=0;i<4;++i) {
        ivec2 corner=ivec2(i%2,i/2);
        ivec2 guidePixel=cell+corner;
        ivec2 source=min(guidePixel*stride,last);
        colors[i]=texelFetch(guideRadiance,guidePixel,0);
        motions[i]=texelFetch(guideMotion,guidePixel,0);
        if(all(equal(source,pixel))) {
            color=colors[i]; motion=motions[i];
            return true;
        }
        float surface=texelFetch(opaqueDepth,source,0).r;
#ifdef NATIVE_CLOUD_TEST_LAYER_FLOOR
        beyondLayer=beyondLayer && belowCloudFloor(source,surface);
#endif
        // Check the full-resolution opaque endpoint before accepting another
        // ray. In particular a pole or tree in a sky cell clips this ray only.
        nearestSurface=max(nearestSurface,surface);
        endpointVaries=endpointVaries||abs(surface-here)>.025*min(surface,here)+1.e-10;
        cmin=min(cmin,colors[i]); cmax=max(cmax,colors[i]);
        minDepth=min(minDepth,motions[i].w); maxDepth=max(maxDepth,motions[i].w);
        minOldDepth=min(minOldDepth,motions[i].z); maxOldDepth=max(maxOldDepth,motions[i].z);
    }
#ifdef NATIVE_CLOUD_TEST_LAYER_FLOOR
    // If all five endpoints lie below every density support, undulating
    // terrain cannot truncate any of their cloud intervals. Silhouette,
    // curvature and motion gates still apply independently below.
    if(beyondLayer && endpointVaries) {
        // Colour and coverage can still change within a cell at a sunlit
        // rim or a gap between lobes. Keep these rays in the exact queue.
        vec4 spread=cmax-cmin;
        const vec3 luma=vec3(.2126,.7152,.0722);
        float low=dot(cmin.rgb,luma);
        // Contrast is relative in shadow. An absolute HDR threshold hides
        // small sunlit wisps on a dark cloud deck at dusk.
        float tolerance=.003+low*mix(.19,.39,smoothstep(.045,.32,low));
        if(cmax.a>.0001 && (spread.a>.26 ||
           (cmin.a<.003 && cmax.a>.05) || dot(spread.rgb,luma)>tolerance ||
           any(greaterThan(spread.rgb,vec3(.16)+.32*cmin.rgb))))
            return refineRay(5u);
        endpointVaries=false;
    }
    // Terrain behind the entire cloud column cannot clip any of its
    // samples. Still check curvature and thin strands like an open sky ray.
    if(beyondLayer)here=0.;
#endif
    // When all pilot rays are optically thick, a distant terrain-depth
    // discontinuity cannot change their visible front. Keep exact rays if
    // any opaque surface is within four centroid distances, or at a wisp.
    if(endpointVaries && (cmin.a<.995 || maxDepth+2.0>=nativeCloudHistoryDepth(nearestSurface)))
        return refineRay(0u);
    // A monotone slope in a resolved tuft can span several guide values and
    // still interpolate accurately. Check the curvature across *adjacent*
    // cells before reusing such rays. A missing/thin isolated filament, a
    // silhouette, or a different opaque endpoint must use its own integral.
    if(cmax.a<.0001) {
        // An empty cell at the silhouette is ambiguous. Only reconstruct
        // clear air using the nearby guide neighbourhood.
        // At a cut, flash or viewport edge keep the current pixel integral.
        ivec2 dims=textureSize(guideRadiance,0);
        if(voxelFrame.cloudHistorySampling.x==0u || any(lessThan(cell,ivec2(1))) ||
           any(greaterThanEqual(cell+2,dims)))return refineRay(1u);
        // Only the near half of a clear cell can need extra support
        // from that side. Keep the full stencil at the centre.
        ivec2 first=ivec2(greaterThan(weight,vec2(.58)))-1;
        ivec2 end=ivec2(2)-ivec2(lessThan(weight,vec2(.42)));
        for(int y=first.y;y<=end.y;++y)
            for(int x=first.x;x<=end.x;++x) {
                if(x>=0&&x<=1&&y>=0&&y<=1)continue;
                if(texelFetch(guideRadiance,cell+ivec2(x,y),0).a>0.0)return refineRay(2u);
            }
        color=vec4(0); motion=vec4(0);
        return true;
    }
    bool compatibleMotion=minOldDepth>=1.0 && maxOldDepth-minOldDepth<=.15 &&
                          maxDepth-minDepth<=.15;
    bool continuousDepth=cmin.a>=.003 && maxDepth-minDepth<=.050 &&
        maxOldDepth-minOldDepth<=.050 && (maxOldDepth<1.0 || minOldDepth>=1.0);
    float body=smoothstep(.02,.64,cmin.a);
    vec4 difference=cmax-cmin;
    // Dense overcast interiors are radiometrically smooth even when their
    // absolute premultiplied value is high.  Accept a wider guide-cell range
    // there; low-opacity rims keep the strict thresholds and continue to
    // execute the exact per-pixel integral.
    float interiorScale=mix(1.0,1.7,smoothstep(.18,.72,cmin.a))*
        mix(1.0,1.25,smoothstep(.45,.9,voxelFrame.precipitation.w));
    bool nearlyUniform=difference.a<=interiorScale*mix(.006,.06,body)&&
        all(lessThanEqual(difference.rgb,interiorScale*(vec3(.004+.042*body)+.018*cmin.rgb)));
    color=mix(mix(colors[0],colors[1],weight.x),mix(colors[2],colors[3],weight.x),weight.y);
    motion=mix(mix(motions[0],motions[1],weight.x),mix(motions[2],motions[3],weight.x),weight.y);
    // Dark rain decks have little colour contrast, so a broad HDR tolerance
    // can erase a large fraction of their visible variation. Keep the tight
    // layer-depth and radiance tests there; ambiguous rays regain the full
    // current integral. Use cloud cover and rain together for a smooth onset.
    float deck=smoothstep(.5,4.0,voxelFrame.precipitation.x)*smoothstep(.46,.76,voxelFrame.precipitation.w);
    // A fully occupied, depth-continuous guide cell is an interior sample,
    // not a silhouette. Reuse it directly even when rain radiance varies
    // more than the thin-edge tolerance; the exact path remains active for
    // all low-opacity or discontinuous cells.
    // A nearly constant centroid does not imply uniform light. Keep
    // resolving curved shadows inside opaque cumulus when HDR varies.
    if(cmin.a>.12 && maxDepth-minDepth<=.35 && (nearlyUniform || all(lessThan(difference.rgb,vec3(.21)+.38*cmin.rgb)))) {
        // An advected lobe may have no predecessor, or switch ownership
        // inside a cell. The current layer is still continuous. Never mix
        // invalid previous NDC values into a plausible history coordinate.
        if(!compatibleMotion)motion.xyz=vec3(0);
        return true;
    }
    // An opacity centroid can move abruptly between two dense lobes even
    // when their outgoing radiance is smooth. Reuse the current radiance in
    // that case, but disable its uncertain correspondence with the old frame.
    // Thin fronts, foreground intersections and lightning retain depth tests.
    bool smoothBody=cmin.a>.30 && maxDepth-minDepth<=.35;
    if((cmin.a>.65 || smoothBody) && nearlyUniform && voxelFrame.lightningLower.w<=0.0) {
        if(!compatibleMotion)motion.xyz=vec3(0);
        return true;
    }
    // An old correspondence can end at a rain front while the four
    // current rays still describe one smooth layer. Reject its history
    // independently of whether its present-day radiance can be reconstructed.
    if(nearlyUniform && cmin.a>=.003 && maxDepth-minDepth<=.050) {
        if(!compatibleMotion)motion.xyz=vec3(0);
        return true;
    }

    // The opacity centroid is poorly conditioned as opacity tends to zero.
    // Test radiance and opacity in that case; invalidate uncertain history.
    // Against foreground geometry and for local lightning, keep exact depth.
    if(!continuousDepth && (here>0.0 || voxelFrame.lightningLower.w>0.0) &&
        (cmin.a<.003 || maxDepth-minDepth>.28))return refineRay(3u);
    ivec2 node=cell;
    ivec2 guideSize=textureSize(guideRadiance,0);
    if(any(lessThan(node,ivec2(1))) || any(greaterThanEqual(node+2,guideSize)) ||
       any(greaterThan((node+2)*stride,last)))return refineRay(4u);
    vec4 dx0[2],dx1[2],dy0[2],dy1[2];
    // Bound interpolation error at this pixel, not at the worst corner
    // of the entire guide tile. Along a resolved edge, pixels close to
    // a measured ray require much less refinement than ones across it.
    vec4 errX=vec4(0),errY=vec4(0);
    for(int i=0;i<2;++i) {
        vec4 x0=colors[2*i],x1=colors[2*i+1],y0=colors[i],y1=colors[2+i];
        dx0[i]=texelFetch(guideRadiance,node+ivec2(-1,i),0)+x1-2.0*x0;
        dx1[i]=texelFetch(guideRadiance,node+ivec2(2,i),0)+x0-2.0*x1;
        dy0[i]=texelFetch(guideRadiance,node+ivec2(i,-1),0)+y1-2.0*y0;
        dy1[i]=texelFetch(guideRadiance,node+ivec2(i,2),0)+y0-2.0*y1;
        errX+=(i==0?1.-weight.y:weight.y)*mix(abs(dx0[i]),abs(dx1[i]),weight.x);
        errY+=(i==0?1.-weight.x:weight.x)*mix(abs(dy0[i]),abs(dy1[i]),weight.y);
    }
    vec2 kernel=.5*weight*(1.-weight);
    vec4 error=kernel.x*errX+kernel.y*errY;
    float alphaTolerance=mix(mix(.006,.025,body),mix(.0025,.013,body),deck);
    vec3 lightTolerance=(vec3(.004+.019*body)+.006*cmin.rgb)*mix(1.,.58,deck);
    // The Hermite term below reproduces constant second derivatives.
    // Estimate the residual from the variation of curvature across the
    // stencil in a resolved body. Keep the original bound on sharp extrema,
    // silhouettes, flashes and partial foreground occlusion.
    if(here==0. && cmin.a>.024 && deck<.01 && voxelFrame.lightningLower.w<=0.) {
        vec4 ex=mix(abs(dx0[0]-dx1[0]),abs(dx0[1]-dx1[1]),weight.y);
        vec4 ey=mix(abs(dy0[0]-dy1[0]),abs(dy0[1]-dy1[1]),weight.x);
        vec4 residual=kernel.x*ex+kernel.y*ey;
        error=min(error,.35*error+.55*residual);
    }
    // The Hermite correction is applied below. A smooth ramp can have
    // appreciable bilinear error but almost no remaining cubic error.
    // Estimate the residual of the *clamped* reconstruction. Accept it
    // only on monotone, resolved runs with a coherent optical centroid.
    vec4 cx=mix(mix(dx0[0],dx1[0],weight.x),mix(dx0[1],dx1[1],weight.x),weight.y);
    vec4 cy=mix(mix(dy0[0],dy1[0],weight.y),mix(dy0[1],dy1[1],weight.y),weight.x);
    vec4 correction=kernel.x*cx+kernel.y*cy;
    vec4 cubic=clamp(color-correction,cmin,cmax);
    if(here==0. && cmin.a>.008 && deck<.01 && voxelFrame.lightningLower.w<=0. &&
       maxDepth-minDepth<.23 && !endpointVaries) {
        // Avoid crossing a local extremum. If opposing edges disagree in
        // slope, the corresponding component keeps its strict error bound.
        vec4 sx=(colors[1]-colors[0])*(colors[3]-colors[2]);
        vec4 sy=(colors[2]-colors[0])*(colors[3]-colors[1]);
        vec4 clipping=abs(color-correction-cubic);
        vec4 variation=kernel.x*mix(abs(dx0[0]-dx1[0]),abs(dx0[1]-dx1[1]),weight.y)
                      +kernel.y*mix(abs(dy0[0]-dy1[0]),abs(dy0[1]-dy1[1]),weight.x);
        vec4 residual=.24*variation+.12*error+clipping;
        error=mix(error,min(error,residual),greaterThanEqual(min(sx,sy),vec4(0)));
        // Use a relative HDR bound on a resolved bright shoulder. The
        // opacity bound remains independent of exposure and scene colour.
        lightTolerance+=.028*cmin.rgb*smoothstep(.008,.11,cmin.a);
    }
    if((voxelFrame.waterCounts.w>>8u)==1u){
        // Spend the intermediate tier on thin rims and high HDR gradients.
        float tighten=mix(.65,.94,smoothstep(.01,.45,cmin.a));
        alphaTolerance*=tighten;
        lightTolerance*=tighten;
    }
    if(error.a>alphaTolerance || any(greaterThan(error.rgb,lightTolerance)))return refineRay(5u);
    color=cubic;
    if(!compatibleMotion) {
        vec4 w=vec4((1.0-weight.x)*(1.0-weight.y),weight.x*(1.0-weight.y),
                    (1.0-weight.x)*weight.y,weight.x*weight.y);
        w*=vec4(colors[0].a,colors[1].a,colors[2].a,colors[3].a);
        motion=vec4(0,0,0,dot(w,vec4(motions[0].w,motions[1].w,motions[2].w,motions[3].w))/
            max(dot(w,vec4(1)),1.e-8));
    }
    return true;
}
