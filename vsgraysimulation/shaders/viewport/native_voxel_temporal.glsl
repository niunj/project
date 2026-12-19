#ifndef VSGRAYSIM_NATIVE_TEMPORAL_GLSL
#define VSGRAYSIM_NATIVE_TEMPORAL_GLSL

layout(local_size_x=8,local_size_y=8,local_size_z=1) in;

layout(set=0,binding=0) uniform sampler2D currentColor;
layout(set=0,binding=1) uniform sampler2D currentMotion;
layout(set=0,binding=2) uniform sampler2D currentDepth;
layout(set=0,binding=3) uniform usampler2D currentObject;
layout(set=0,binding=4) uniform sampler2D priorColor;
layout(set=0,binding=5) uniform usampler2D priorDepth;
layout(set=0,binding=6) uniform usampler2D priorObject;
layout(NATIVE_TEMPORAL_FORMAT,set=0,binding=7) uniform writeonly image2D nextColor;
layout(r32ui,set=0,binding=8) uniform writeonly uimage2D nextDepth;
layout(r32ui,set=0,binding=9) uniform writeonly uimage2D nextObject;

layout(push_constant) uniform NativeTemporalControl {
    vec2 jitterDelta;
    uint historyValid;
    uint compareObjectIds;
} temporal;

vec3 ycocg(vec3 rgb) {
    return vec3(dot(rgb,vec3(.25,.5,.25)),.5*(rgb.r-rgb.b),.25*(2.0*rgb.g-rgb.r-rgb.b));
}

vec3 rgbFromYCoCg(vec3 value) {
    return vec3(value.x+value.y-value.z,value.x+value.z,value.x-value.y-value.z);
}

bool finiteRadiance(vec3 value) {return !any(isnan(value))&&!any(isinf(value));}

bool matchesDepth(float value,float expected) {
    // Motion.z stores the same surface projected into the previous camera.
    // A relative epsilon retains useful precision across a reverse-Z globe.
    return value>0.0&&expected>0.0&&abs(value-expected)<=max(4.e-8,max(value,expected)*.012);
}

vec3 temporalBlend(ivec2 pixel,ivec2 size,vec3 current,float depth,uint objectId) {
    vec4 motion=texelFetch(currentMotion,pixel,0);
    // Signed private tags preserve motion validity. Resolve only partial
    // silhouettes, with a small symmetric correction for holes in a crown.
    bool crown=abs(motion.w)>=4.&&abs(motion.w)<5.5;
    bool wet=abs(motion.w)>=6.;
    if(crown || depth==0. || wet) {
        vec3 sum=vec3(0);
        float total=0.,leafSupport=0.;
        float y0=ycocg(current).x;
        for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i) {
            if(i==0&&j==0)continue;
            ivec2 q=pixel+ivec2(i,j);
            if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,size)))continue;
            float tag=abs(texelFetch(currentMotion,q,0).w);
            bool otherLeaf=tag>=4.&&tag<5.5;
            if(!crown&&!wet&&!otherLeaf)continue;
            float z=texelFetch(currentDepth,q,0).r;
            float w=i*j==0?1.:.50;
            if(wet) {
                if(tag<6.||abs(tag-abs(motion.w))>.19||abs(z-depth)>.025*max(z,depth)||
                   texelFetch(currentObject,q,0).r!=objectId)continue;
            } else if(crown&&z>depth*1.025&&!otherLeaf)continue;
            vec3 tap=texelFetch(currentColor,q,0).rgb;
            if(!finiteRadiance(tap))continue;
            if(otherLeaf)leafSupport+=w;
            if(crown) {
                if(otherLeaf&&matchesDepth(z,depth))continue;
                // Keep a solar disc or bright cloud from bleeding through
                // opaque branches. Soft clipping affects the AA tap only.
                tap*=min(1.,max(.5,5.*y0)/max(1.e-6,ycocg(tap).x));
            }
            sum+=w*tap;
            total+=w;
        }
        if(total>0.) {
            vec3 avg=sum/total;
            float blend=0.;
            if(crown) {
                float hole=1.-clamp(abs(motion.w)-4.,0.,1.);
                blend=min(.63,(.27+.70*hole)*smoothstep(0.,5.,total));
            } else if(wet) {
                float avgLuma=ycocg(avg).x;
                float contrast=abs(y0-avgLuma)/max(.02,avgLuma);
                blend=(.13+.69*smoothstep(.065,.72,contrast))*smoothstep(1.75,4.8,total);
            } else {
                // Filter a one-pixel sky gap more than a clean outer edge.
                blend=.29*smoothstep(1.,6.,leafSupport);
            }
            current=mix(current,avg,blend);
        }
    }
    // Resolve only fine grass edges. Reverse-Z rejects foreground taps,
    // silhouettes against the sky and distant surfaces across a gap.
    if(abs(motion.w)>=2.&&abs(motion.w)<3.&&depth>0.) {
        float coverage=abs(motion.w)-2.;
        vec3 behind=vec3(0);
        float support=0.;
        for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x) {
            if(x==0&&y==0)continue;
            ivec2 q=pixel+ivec2(x,y);
            if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,size)))continue;
            float z=texelFetch(currentDepth,q,0).r;
            if(z>=depth||z<depth*.69||texelFetch(currentObject,q,0).r==0u)continue;
            vec3 sampleColor=texelFetch(currentColor,q,0).rgb;
            if(!finiteRadiance(sampleColor))continue;
            float w=smoothstep(.69,.92,z/depth)*(x*y==0?1.:.41);
            behind+=w*sampleColor;
            support+=w;
        }
        if(support>0.)current=mix(current,behind/support,(1.-coverage)*min(.86,support));
    }
    if(temporal.historyValid==0u||objectId==0u||!(depth>0.0))return current;
    if(motion.w<.5||motion.z<=0.0||any(isnan(motion))||any(isinf(motion)))return current;

    vec2 location=(vec2(pixel)+.5)/vec2(size);
    vec2 velocity=motion.xy+temporal.jitterDelta;
    vec2 previousPixel=(location+velocity)*vec2(size)-.5;
    if(any(lessThan(previousPixel,vec2(-.5)))||any(greaterThanEqual(previousPixel,vec2(size)-.5)))return current;
    ivec2 topLeft=ivec2(floor(previousPixel));
    vec2 fraction=fract(previousPixel);
    vec3 history=vec3(0);
    float weight=0.0;
    // Interpolate only valid taps. Linear sampling without this mask leaks
    // the previous silhouette into a newly visible background or object.
    for(int y=0;y<=1;++y)for(int x=0;x<=1;++x) {
        ivec2 tap=topLeft+ivec2(x,y);
        if(any(lessThan(tap,ivec2(0)))||any(greaterThanEqual(tap,size)))continue;
        float depthAtTap=uintBitsToFloat(texelFetch(priorDepth,tap,0).r);
        if(!matchesDepth(depthAtTap,motion.z))continue;
        if(temporal.compareObjectIds!=0u&&texelFetch(priorObject,tap,0).r!=objectId)continue;
        vec3 old=texelFetch(priorColor,tap,0).rgb;
        if(!finiteRadiance(old))continue;
        float coverage=(x==0?1.0-fraction.x:fraction.x)*(y==0?1.0-fraction.y:fraction.y);
        history+=max(old,vec3(0))*coverage;
        weight+=coverage;
    }
    if(weight<=.1)return current;

    vec3 center=ycocg(current);
    vec3 lower=center,upper=center,mean=center,moment2=center*center;
    float count=1.0;
    for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x) {
        if(x==0&&y==0)continue;
        ivec2 tap=pixel+ivec2(x,y);
        if(any(lessThan(tap,ivec2(0)))||any(greaterThanEqual(tap,size)))continue;
        if(texelFetch(currentObject,tap,0).r!=objectId||!matchesDepth(texelFetch(currentDepth,tap,0).r,depth))continue;
        vec3 value=texelFetch(currentColor,tap,0).rgb;
        if(!finiteRadiance(value))continue;
        value=ycocg(max(value,vec3(0)));
        lower=min(lower,value);upper=max(upper,value);
        mean+=value;moment2+=value*value;
        count+=1.0;
    }
    mean/=count;
    vec3 deviation=sqrt(max(vec3(0),moment2/count-mean*mean));
    vec3 limitLo=max(lower,min(center,mean-1.50*deviation));
    vec3 limitHi=min(upper,max(center,mean+1.50*deviation));
    vec3 prior=ycocg(history/weight);
    vec3 clamped=clamp(prior,limitLo,limitHi);

    float pixelSpeed=length(velocity*vec2(size));
    // Luma alone misses chroma flicker: a glint that alternates between a
    // warm sparkle and dark water keeps similar brightness while its colour
    // jumps. Including the chroma terms makes the blend reactive there too.
    float disagreement=(abs(prior.x-clamped.x)+.5*abs(prior.y-clamped.y)+.5*abs(prior.z-clamped.z))/
        max(.05,max(prior.x,center.x));
    float reactive=1.0-smoothstep(.10,.60,disagreement);
    // Where the current neighbourhood already sparkles, heavy history
    // averaging smears the flicker into a shimmer. Trust the fresh frame.
    float sparkle=deviation.x/max(.08,mean.x);
    float stability=1.0-.55*smoothstep(.30,.85,sparkle);
    float blend=mix(.91,.47,smoothstep(.3,13.0,pixelSpeed))*smoothstep(.12,.80,weight)*reactive*stability;
    if(crown||wet) {
        // A valid previous sample of a fine moving leaf or reflective film
        // still has value when the footprint straddles a high-contrast edge.
        // Never relax depth or identity checks for newly revealed pixels.
        float retain=mix(.76,.39,smoothstep(.4,9.,pixelSpeed));
        blend=max(blend,retain*smoothstep(.24,.85,weight)*reactive);
    }
    return max(vec3(0),mix(current,rgbFromYCoCg(clamped),blend));
}

void main() {
    ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);
    ivec2 size=imageSize(nextColor);
    if(any(greaterThanEqual(pixel,size)))return;
    vec4 current=texelFetch(currentColor,pixel,0);
    if(!finiteRadiance(current.rgb))current.rgb=vec3(0);
    float depth=texelFetch(currentDepth,pixel,0).r;
    uint objectId=texelFetch(currentObject,pixel,0).r;
    current.rgb=temporalBlend(pixel,size,max(current.rgb,vec3(0)),depth,objectId);
    imageStore(nextColor,pixel,current);
    imageStore(nextDepth,pixel,uvec4(floatBitsToUint(depth),0u,0u,0u));
    imageStore(nextObject,pixel,uvec4(objectId,0u,0u,0u));
}

#endif
