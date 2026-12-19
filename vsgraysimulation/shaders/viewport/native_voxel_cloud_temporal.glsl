#include "native_voxel_cloud_temporal_depth.glsl"
#include "native_voxel_storm_light.glsl"

layout(local_size_x=8,local_size_y=8) in;
layout(set=0,binding=0) uniform sampler2D rawCloud;
layout(set=0,binding=1) uniform sampler2D cloudMotion;
layout(set=0,binding=2) uniform sampler2D opaqueDepth;
layout(set=0,binding=3) uniform sampler2D previousCloud;
layout(set=0,binding=4) uniform sampler2D previousMeta;
layout(rgba16f,set=0,binding=5) uniform writeonly image2D nextCloud;
layout(r32f,set=0,binding=6) uniform writeonly image2D nextMeta;
layout(NATIVE_TEMPORAL_CLOUD_HDR,set=0,binding=7) uniform image2D outputHdr;
layout(push_constant) uniform NativeCloudHistoryControl {
    uvec4 options; // prior usable, packed checkerboard, current parity
    mat4 inverseClip;
    vec4 lightningLower,lightningUpper,eyeAndExtinction;
} history;

bool validPixel(ivec2 pixel,ivec2 size) {
    return all(greaterThanEqual(pixel,ivec2(0)))&&all(lessThan(pixel,size));
}

bool observedPixel(ivec2 pixel) {
    return history.options.y==0u||(uint(pixel.x^pixel.y)&1u)==history.options.z;
}

ivec2 packedPixel(ivec2 pixel) {
    return history.options.y==0u?pixel:ivec2(pixel.x/2,pixel.y);
}

struct CloudObservation {vec4 color,motion;};

CloudObservation fetchCloud(ivec2 pixel) {
    ivec2 texel=packedPixel(pixel);
    return CloudObservation(texelFetch(rawCloud,texel,0),texelFetch(cloudMotion,texel,0));
}

float layerDepthTolerance(float depth) {
    return mix(.059,.17,smoothstep(7.0,16.0,depth));
}

float reconstructionSupport(CloudObservation tap,ivec2 pixel,float depth,float tolerance) {
    if(tap.color.a<=.0001)
        return float(nativeCloudHistoryDepth(texelFetch(opaqueDepth,pixel,0).r)+.045>=depth);
    return 1.0-smoothstep(.9,2.1,abs(tap.motion.w-depth)/tolerance);
}

CloudObservation reconstructCloud(ivec2 pixel,ivec2 size,float occluder,vec3 background) {
    const ivec2 offsets[4]=ivec2[4](ivec2(-1,0),ivec2(1,0),ivec2(0,-1),ivec2(0,1));
    const vec3 luminance=vec3(.2126,.7152,.0722);
    CloudObservation samples[4];
    float closest=48.0;
    float farthest=0.,leastOpacity=1.,mostOpacity=0.;
    for(int i=0;i<4;++i) {
        samples[i]=CloudObservation(vec4(0),vec4(0));
        ivec2 tap=pixel+offsets[i];
        if(!validPixel(tap,size))continue;
        CloudObservation candidate=fetchCloud(tap);
        if(candidate.color.a<=.0001||candidate.motion.w<1.0||
           candidate.motion.w>occluder+layerDepthTolerance(candidate.motion.w))continue;
        closest=min(closest,candidate.motion.w);
        farthest=max(farthest,candidate.motion.w);
        leastOpacity=min(leastOpacity,candidate.color.a);
        mostOpacity=max(mostOpacity,candidate.color.a);
        candidate.motion.xy-=2.0*vec2(offsets[i])/vec2(size);
        samples[i]=candidate;
    }
    if(closest>=48.0)return CloudObservation(vec4(0),vec4(0));

    // The checkerboard provides opposing rays at one and three pixels.
    // Use both directions with continuous edge weights. A hard choice of
    // axis changes the reconstructed silhouette when the parity flips.
    CloudObservation result=CloudObservation(vec4(0),vec4(0));
    float tolerance=layerDepthTolerance(closest);
    // Centroids jump when two sky layers exchange dominance. Reconstruct
    // their integrated colour continuously if coverage agrees, but reject
    // the ambiguous history instead of selecting the nearest layer.
    float spread=farthest-closest;
    float continuity=occluder>=47.9 ? 1.-smoothstep(.025,.17,mostOpacity-leastOpacity) : 0.;
    float baseTolerance=tolerance;
    tolerance=max(tolerance,continuity*spread*1.2);
    float colorWeight=0.0,depthWeight=0.0,motionWeight=0.0;
    vec2 motionVariance=vec2(0);
    for(int i=0;i<4;i+=2) {
        ivec2 a=pixel+offsets[i],b=pixel+offsets[i+1];
        float sa=validPixel(a,size)?reconstructionSupport(samples[i],a,closest,tolerance):0.0;
        float sb=validPixel(b,size)?reconstructionSupport(samples[i+1],b,closest,tolerance):0.0;
        float support=.5*(sa+sb);
        if(support<=.001)continue;
        vec4 left=samples[i].color,right=samples[i+1].color;
        vec4 estimate=(sa*left+sb*right)/(sa+sb);
        ivec2 farA=pixel+3*offsets[i],farB=pixel+3*offsets[i+1];
        if(estimate.a>.0001&&sa*sb>.5&&validPixel(farA,size)&&validPixel(farB,size)) {
            CloudObservation fa=fetchCloud(farA),fb=fetchCloud(farB);
            float cubic=reconstructionSupport(fa,farA,closest,tolerance)*
                        reconstructionSupport(fb,farB,closest,tolerance);
            // The four-point midpoint restores the detail lost to averaging.
            // Limit its correction to the opposing samples to avoid halos.
            estimate=clamp(estimate+(.0625*cubic)*(left+right-fa.color-fb.color),
                min(left,right),max(left,right));
        }
        // Weight according to what the edge changes in the composite.
        // Extinction and emitted radiance can partially cancel over sky.
        vec4 delta=left-right;
        float contrast=abs(dot(delta.rgb-delta.a*background,luminance))+.015*abs(delta.a);
        float weight=support*support/(.002+contrast);
        result.color+=estimate*weight;
        colorWeight+=weight;
        for(int j=0;j<2;++j) {
            CloudObservation sampleValue=samples[i+j];
            float contribution=weight*(j==0?sa*left.a:sb*right.a);
            result.motion.w+=sampleValue.motion.w*contribution;
            depthWeight+=contribution;
            if(sampleValue.motion.z<1.0)continue;
            // Use pixel displacement relative to the current centre. Raw
            // NDC second moments lose precision near the screen edges.
            vec2 displacement=(sampleValue.motion.xy*.5+.5)*vec2(size)-.5-vec2(pixel);
            motionVariance+=displacement*displacement*contribution;
            result.motion.xyz+=sampleValue.motion.xyz*contribution;
            motionWeight+=contribution;
        }
    }
    result.color/=max(1.e-6,colorWeight);
    result.motion.w/=max(1.e-6,depthWeight);
    result.motion.xyz/=max(1.e-6,motionWeight);
    vec2 meanMotion=(result.motion.xy*.5+.5)*vec2(size)-.5-vec2(pixel);
    vec2 variance=max(vec2(0),motionVariance/max(1.e-6,motionWeight)-meanMotion*meanMotion);
    // A weighted average of two different reprojections can land in clear
    // air or another bank. Retain current radiance but reject that history.
    if((spread>2.*baseTolerance && continuity>0.)||motionWeight<.55*depthWeight||
       variance.x+variance.y>1.44)result.motion.xyz=vec3(0);
    return result;
}

vec4 resolveCloud(ivec2 pixel,ivec2 size,vec4 current,vec4 motion,float currentOccluder,bool estimated) {
    float cloudDepth=motion.w;
    if(history.options.x==0u||current.a<=.0001||motion.z<1.0||cloudDepth<1.0||
       currentOccluder+.055<cloudDepth||any(greaterThanEqual(abs(motion.xy),vec2(1.0))))
        return current;

    vec2 oldPixel=(motion.xy*.5+.5)*vec2(size)-.5;
    ivec2 tile=ivec2(floor(oldPixel));
    vec2 fraction=fract(oldPixel);
    float tolerance=layerDepthTolerance(motion.z);
    vec4 oldCloud=vec4(0);
    float weight=0.0,clearWeight=0.0,measured=0.;
    // Estimate the missing subpixel sample from directly traced taps in
    // the previous parity. Keep their centroid so reprojection can remove
    // the offset along the local HDR gradient instead of blurring it.
    vec4 detailSum=vec4(0);
    vec2 sampleCentre=vec2(0);
    float detailWeight=0.;
    for(int y=0;y<=1;++y)for(int x=0;x<=1;++x) {
        ivec2 tap=tile+ivec2(x,y);
        if(!validPixel(tap,size))continue;
        vec2 meta=unpackHalf2x16(floatBitsToUint(texelFetch(previousMeta,tap,0).r));
        bool reconstructed=meta.x<0.;
        meta.x=abs(meta.x);
        if(meta.x<1.0||meta.y+.045<motion.z)continue;
        float blend=(x==0?1.0-fraction.x:fraction.x)*(y==0?1.0-fraction.y:fraction.y);
        // A ray that saw clear air up to this depth is a measured zero
        // opacity in the bilinear footprint. Renormalising only the occupied
        // taps pulls the dense side of a moving silhouette into the fringe.
        if(meta.x>=48.0) {
            clearWeight+=blend;
            continue;
        }
        float difference=abs(meta.x-motion.z);
        if(difference>=tolerance)continue;
        vec4 oldSample=texelFetch(previousCloud,tap,0);
        if(oldSample.a<=.0001||any(isnan(oldSample))||any(isinf(oldSample)))continue;
        blend*=1.0-smoothstep(tolerance*.36,tolerance,difference);
        if(estimated&&!reconstructed) {
            vec2 delta=vec2(x,y)-fraction;
            float kernel=blend*max(.0,1.-dot(delta,delta));
            sampleCentre+=kernel*delta;
            detailSum+=kernel*oldSample;
            detailWeight+=kernel;
        }
        measured+=reconstructed?0.:blend;
        oldCloud+=oldSample*blend;
        weight+=blend;
    }
    if(weight<.13)return current;
    oldCloud/=weight+clearWeight;

    // Variance clip only along the same cloud layer. A neighbouring heavier
    // cloud cannot authorize retaining stale opacity on a thin fringe.
    vec4 mean=current,moment=current*current,low=current,high=current;
    vec4 dx=vec4(0),dy=vec4(0);
    vec2 support=vec2(0);
    float count=1.0;
    for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x) {
        if(x==0&&y==0)continue;
        ivec2 tap=pixel+ivec2(x,y);
        if(!validPixel(tap,size)||!observedPixel(tap))continue;
        CloudObservation observed=fetchCloud(tap);
        float depth=observed.motion.w;
        if(depth<1.0||abs(depth-cloudDepth)>tolerance)continue;
        vec4 value=observed.color;
        // In an optically thin fringe a small absolute difference can be
        // several times the entire current optical depth (tau ~= alpha).
        if(abs(value.a-current.a)>min(.17+.21*current.a,.014+.58*current.a))continue;
        if(estimated) {
            // The current checkerboard supplies only axial neighbours
            // here. Opposing samples define a centred first derivative.
            dx+=float(x)*(value-current);
            dy+=float(y)*(value-current);
            support+=abs(vec2(x,y));
        }
        mean+=value;
        moment+=value*value;
        low=min(low,value);
        high=max(high,value);
        count+=1.0;
    }
    mean/=count;
    vec4 variance=sqrt(max(vec4(0),moment/count-mean*mean));
    vec4 minimum=max(low,min(current,mean-1.45*variance));
    vec4 maximum=min(high,max(current,mean+1.45*variance));
    if(estimated&&detailWeight>.08&&clearWeight<.18) {
        vec2 offset=sampleCentre/detailWeight;
        vec4 gradient=(support.x>1.5?.5*offset.x:0.)*dx+(support.y>1.5?.5*offset.y:0.)*dy;
        vec4 subpixelSample=detailSum/detailWeight-gradient;
        float subpixel=smoothstep(.08,.54,detailWeight)*(1.-smoothstep(.28,.78,length(offset)));
        float agreement=1.-smoothstep(.019,.12,abs(subpixelSample.a-current.a));
        oldCloud=mix(oldCloud,subpixelSample,.89*subpixel*agreement*(1.-smoothstep(.0,.18,clearWeight)));
    }
    float speed=length(oldPixel-vec2(pixel));
    float instability=max(abs(oldCloud.a-current.a)*2.9, max(max(abs(oldCloud.r-current.r),abs(oldCloud.g-current.g)),
        abs(oldCloud.b-current.b))/max(.14,max(max(current.r,current.g),current.b)));
    float strength=mix(.34,.79,smoothstep(.06,.57,current.a))*mix(.64,1.0,smoothstep(7.5,13.0,cloudDepth));
    // The measured parity swaps each frame. At a fine rim, use the
    // previous directly observed sample to fill this frame's gap. Avoid
    // repeated interpolation back into a fresh, measured edge.
    float observed=measured/weight;
    float rim=(1.-smoothstep(.22,.81,current.a))*smoothstep(.002,.045,current.a);
    if(estimated)strength=mix(strength,.86,.35);
    float confidence=observed*(1.-smoothstep(.05,.45,clearWeight));
    float stable=1.-smoothstep(.035,.24,abs(oldCloud.a-current.a)/max(.09,current.a));
    strength*=mix(1.,mix(.51,1.,observed),rim);
    if(estimated)strength=mix(strength,.81,rim*confidence*stable);
    // Authored flashes are current-frame events, not history samples.
    if(history.lightningLower.w>0.)strength=0.;
    strength*=smoothstep(.12,.80,weight)*(1.0-smoothstep(.16,.63,instability))*(1.0-smoothstep(7.0,38.0,speed));
    // Clip the premultiplied radiance and opacity along one segment. Four
    // independent clamps can manufacture a new scattering colour at a rim.
    vec4 delta=oldCloud-current;
    vec4 limits=mix(current-minimum,maximum-current,greaterThanEqual(delta,vec4(0)));
    vec4 factor=min(vec4(1.0),limits/max(abs(delta),vec4(1.e-6)));
    factor=mix(vec4(1.0),factor,greaterThan(abs(delta),vec4(1.e-6)));
    return current+delta*(strength*min(min(factor.r,factor.g),min(factor.b,factor.a)));
}

vec3 compositeLightning(ivec2 pixel,ivec2 size,float cloudOpacity,float cloudDepth) {
    if(history.lightningLower.w<=0.0)return vec3(0);
    vec2 ndc=2.0*(vec2(pixel)+.5)/vec2(size)-1.0;
    vec3 eye=history.eyeAndExtinction.xyz;
    vec4 farPoint=history.inverseClip*vec4(ndc,0,1);
    vec3 direction=normalize(farPoint.xyz-eye*farPoint.w);
    float surface=texelFetch(opaqueDepth,pixel,0).r;
    float limit=160000.0;
    if(surface>0.0) {
        vec4 p=history.inverseClip*vec4(ndc,surface,1.0);
        if(p.w>1.e-9)limit=min(limit,length(p.xyz/p.w-eye));
    }
    float extinction=history.eyeAndExtinction.w;
    float volumeDistance=160000.0,occlusion=0.0;
    vec3 scattering=vec3(0);
    if(cloudOpacity>.0001&&cloudDepth>=1.0&&cloudDepth<48.0) {
        vec4 p=history.inverseClip*vec4(ndc,exp2(1.0-cloudDepth),1.0);
        if(p.w>1.e-9) {
            vec3 point=p.xyz/p.w;
            volumeDistance=length(point-eye);
            occlusion=cloudOpacity;
            float transmission=exp(-min(6.0,volumeDistance*max(.00001,.18*extinction)));
            scattering=1.7*cloudOpacity*transmission*
                nativeStormCloudGlow(point,history.lightningUpper.xyz,history.lightningLower.w);
        }
    }
    return scattering+nativeStormChannel(eye,direction,history.lightningLower,history.lightningUpper,
        1.15/float(max(1,size.y)),limit,vec3(extinction,occlusion,volumeDistance));
}

// Compare two opposing pairs from the measured parity. At a thin edge
// one pair generally follows the contour. Correct an impulse only if both
// axes disagree with the centre in the same direction.
vec4 nativeCloudOutlier(ivec2 p,ivec2 size,vec4 centre,vec3 sky,bool estimated) {
    if(any(lessThan(p,ivec2(1)))||any(greaterThanEqual(p,size-1)))return centre;
    const vec3 Y=vec3(.2126,.7152,.0722);
    float bg=dot(sky,Y);
    float v=dot(centre.rgb,Y)-bg*centre.a;
    vec4 estimate=vec4(0);
    float weight=0.,low=1.e20,high=-1.e20;
    for(int axis=0;axis<2;++axis) {
        ivec2 delta=estimated?ivec2(1-axis,axis):ivec2(1,1-2*axis);
        ivec2 a=p-delta,b=p+delta;
        if(texelFetch(opaqueDepth,a,0).r>0.||texelFetch(opaqueDepth,b,0).r>0.)return centre;
        vec4 left=texelFetch(rawCloud,packedPixel(a),0);
        vec4 right=texelFetch(rawCloud,packedPixel(b),0);
        float l=dot(left.rgb,Y)-bg*left.a;
        float r=dot(right.rgb,Y)-bg*right.a;
        float span=abs(l-r);
        float m=.5*(l+r);
        low=min(low,m-.31*span);
        high=max(high,m+.31*span);
        float w=1./(.002+span+.012*abs(left.a-right.a));
        estimate+=.5*w*(left+right);
        weight+=w;
    }
    float band=.001+.008*max(.05,bg+v);
    float impulse=smoothstep(band,3.5*band,max(low-v,v-high));
    return mix(centre,estimate/weight,.85*impulse);
}

void main() {
    ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);
    ivec2 size=imageSize(outputHdr);
    if(!validPixel(pixel,size))return;
    bool estimated=!observedPixel(pixel);
    float occluder=48.0;
    CloudObservation observation;
    vec4 background;
    if(estimated) {
        occluder=nativeCloudHistoryDepth(texelFetch(opaqueDepth,pixel,0).r);
        background=imageLoad(outputHdr,pixel);
        observation=reconstructCloud(pixel,size,occluder,background.rgb);
    } else observation=fetchCloud(pixel);
    if(observation.color.a<=.0001) {
        imageStore(nextCloud,pixel,vec4(0));
        if(!estimated)occluder=nativeCloudHistoryDepth(texelFetch(opaqueDepth,pixel,0).r);
        // A reconstructed empty pixel did not trace a clear ray. Only the
        // directly sampled parity may contribute transparent history taps.
        imageStore(nextMeta,pixel,vec4(uintBitsToFloat(packHalf2x16(vec2(estimated?0.0:48.0,occluder)))));
        if(history.lightningLower.w>0.0)
            imageStore(outputHdr,pixel,imageLoad(outputHdr,pixel)+vec4(compositeLightning(pixel,size,0.0,48.0),0.0));
        return;
    }
    if(!estimated) {
        occluder=nativeCloudHistoryDepth(texelFetch(opaqueDepth,pixel,0).r);
        background=imageLoad(outputHdr,pixel);
    }
    if(occluder>=47.9&&history.lightningLower.w<=0.)
        observation.color=nativeCloudOutlier(pixel,size,observation.color,background.rgb,estimated);
    vec4 cloud=resolveCloud(pixel,size,observation.color,observation.motion,occluder,estimated);
    imageStore(nextCloud,pixel,cloud);
    // The low half's sign is in the FP32 mantissa. It records checkerboard
    // reconstruction without changing precision or requiring another target.
    float depth=observation.motion.w;
    float storedDepth=depth>=1.0?(estimated?-depth:depth):0.;
    imageStore(nextMeta,pixel,vec4(uintBitsToFloat(packHalf2x16(vec2(storedDepth,occluder)))));
    vec4 composed=cloud+background*(1.0-cloud.a);
    // Retain only the unlit cloud in history. The transient is evaluated on
    // every display pixel, even on frames that trace only one checkerboard parity.
    composed.rgb+=compositeLightning(pixel,size,cloud.a,depth);
    imageStore(outputHdr,pixel,composed);
}
