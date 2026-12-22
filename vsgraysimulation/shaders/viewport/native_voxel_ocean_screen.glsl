#ifndef NATIVE_VOXEL_OCEAN_SCREEN_GLSL
#define NATIVE_VOXEL_OCEAN_SCREEN_GLSL

layout(set=2,binding=4) uniform sampler2D oceanBounds;

struct NativeOceanScreenHit {
    vec3 color;
    float travel;
    float confidence;
    float datumDepth;
};

vec3 nativeOceanDepthPoint(ivec2 pixel,float depth,ivec2 extent) {
    vec2 ndc=(vec2(pixel)+.5)*2.0/vec2(extent)-1.0;
    vec4 world=voxelFrame.inverseClip*vec4(ndc,depth,1.0);
    return world.xyz/max(world.w,1.e-9);
}

float nativeOceanClipLimit(float a,float b,float limit) {
    return b>=0.0?limit:min(limit,max(0.0,a/max(a-b,1.e-8)));
}

bool nativeOceanClipRay(vec4 start,inout vec4 finish) {
    if(start.w<=0.0||start.z<=0.0||start.z>start.w||any(greaterThanEqual(abs(start.xy),vec2(start.w))))return false;
    float end=1.0;
    end=nativeOceanClipLimit(start.z,finish.z,end);
    end=nativeOceanClipLimit(start.w-start.z,finish.w-finish.z,end);
    end=nativeOceanClipLimit(start.w-start.x,finish.w-finish.x,end);
    end=nativeOceanClipLimit(start.w+start.x,finish.w+finish.x,end);
    end=nativeOceanClipLimit(start.w-start.y,finish.w-finish.y,end);
    end=nativeOceanClipLimit(start.w+start.y,finish.w+finish.y,end);
    finish=mix(start,finish,end*.9998);
    return end>.001&&finish.w>0.0;
}

vec3 nativeOceanReadScene(vec2 samplePixel,ivec2 pixel,ivec2 extent,float depth,float width,
                         out float coverage) {
    vec2 texel=samplePixel-.5;
    ivec2 base=ivec2(floor(texel));
    vec2 fraction=fract(texel);
    // Filter within the surface that produced the hit. Depth-aware
    // coverage also fades a subpixel silhouette back into the sky lobe.
    float span=clamp(width-.5,0.0,4.0);
    vec3 radiance=vec3(0);
    coverage=0.0;
    for(int i=0;i<4;++i) {
        ivec2 corner=ivec2(i&1,i>>1);
        ivec2 tap=base+corner+ivec2(round(span*vec2(2*corner-1)));
        if(any(lessThan(tap,ivec2(0)))||any(greaterThanEqual(tap,extent)))continue;
        float adjacent=texelFetch(sceneDepth,tap,0).r;
        if(adjacent<=0.0)continue;
        vec2 bilinear=mix(1.0-fraction,fraction,vec2(corner));
        float difference=abs(adjacent-depth)/max(4.e-8,depth);
        float weight=bilinear.x*bilinear.y*(1.0-smoothstep(.014,.055,difference));
        if(weight<=0.0)continue;
        radiance+=weight*texelFetch(sceneColor,tap,0).rgb;
        coverage+=weight;
    }
    return coverage>.01?radiance/coverage:texelFetch(sceneColor,pixel,0).rgb;
}

NativeOceanScreenHit nativeOceanTraceScene(vec3 origin,vec3 direction,
                                           float range,float roughness,float mediumSign,float budget) {
    NativeOceanScreenHit result=NativeOceanScreenHit(vec3(0),0.0,0.0,0.0);
    if(NATIVE_OCEAN_FRAME.spectral.w==0u||range<=.18||dot(direction,direction)<.36)return result;
    vec4 start=voxelFrame.cameraClip*vec4(origin,1.0);
    vec4 finish=start+voxelFrame.cameraClip*vec4(direction*range,0.0);
    if(!nativeOceanClipRay(start,finish))return result;
    vec3 a=start.xyz/start.w,b=finish.xyz/finish.w;
    ivec2 extent=textureSize(sceneDepth,0);
    vec2 pixels=.5*(b.xy-a.xy)*vec2(extent);
    float pixelLength=length(pixels);
    if(pixelLength<1.4)return result;

    // Bound long glancing rays by their filtered reflection weight.
    // Dense samples near the origin retain contact detail at a hull or beach.
    float limit=mix(8.,18.,budget);
    if(voxelFrame.waterCounts.z==1u)limit-=3.*smoothstep(.11,.34,roughness)*(1.-budget);
    if(voxelFrame.waterCounts.z>=2u)limit+=(voxelFrame.waterCounts.z==3u?6.:3.)*budget;
    int steps=int(clamp(ceil(pixelLength*.22),4.0,round(limit)));
    // Test the complete, clipped ray against up to four blocks. Long
    // rays retain the original loop without an additional fetch per tap.
    vec2 bias=vec2(.01);
    ivec2 lo=ivec2(max(vec2(0),(min(a.xy,b.xy)*.5+.5)*vec2(extent)-bias))>>5;
    ivec2 hi=ivec2(min(vec2(extent-1),(max(a.xy,b.xy)*.5+.5)*vec2(extent)+bias))>>5;
    if(all(lessThanEqual(hi-lo,ivec2(1)))) {
        if(all(equal(lo,hi))) {
            vec3 bounds=texelFetch(oceanBounds,lo,0).xyz;
            if(bounds.z==0.||max(a.z,b.z)<bounds.x||min(a.z,b.z)>bounds.y)return result;
        } else {
            vec2 uv=vec2(lo+1)/vec2(textureSize(oceanBounds,0));
            vec4 closest=textureGather(oceanBounds,uv,1);
            if(all(lessThan(closest,vec4(min(a.z,b.z)))))return result;
        }
    }
    int previousPixel=-1;
    float previous=0.0;
    for(int i=1;i<=steps;++i) {
        float u=float(i)/float(steps);
        float end=u*(.32+.68*u);
        float samplePosition=.45*previous+.55*end;
        vec2 samplePixel=((a.xy+(b.xy-a.xy)*samplePosition)*.5+.5)*vec2(extent);
        ivec2 pixel=ivec2(samplePixel);
        float before=previous;
        previous=end;
        if(any(lessThan(pixel,ivec2(0)))||any(greaterThanEqual(pixel,extent)))break;
        int linear=pixel.y*extent.x+pixel.x;
        if(linear==previousPixel)continue;
        previousPixel=linear;
        float depth=texelFetch(sceneDepth,pixel,0).r;
        float first=mix(a.z,b.z,before),last=mix(a.z,b.z,end);
        float tolerance=max(3.e-8,depth*.0025);
        if(depth<=0.0||depth<min(first,last)-tolerance||depth>max(first,last)+tolerance)continue;

        vec3 point=nativeOceanDepthPoint(pixel,depth,extent);
        if(any(isnan(point))||any(isinf(point)))continue;
        vec3 offset=point-origin;
        float travel=dot(offset,direction);
        if(travel<.10||travel>range)continue;
        float height=point.y-nativeOceanDatum(point.xz).x;
        if(mediumSign*height<-.055)continue;
        float deviation=length(offset-direction*travel);
        float pixelWorld=clamp(distance(point,voxelFrame.eye.xyz)*voxelFrame.metrics.y,.006,4.0);
        float allowed=max(.10,pixelWorld*2.3);
        if(deviation>allowed)continue;

        vec2 uv=(vec2(pixel)+.5)/vec2(extent);
        vec2 edge=min(uv,1.0-uv);
        float confidence=smoothstep(.005,.075,min(edge.x,edge.y))*
            (1.0-smoothstep(.35,1.0,deviation/allowed))*(1.0-smoothstep(.62,1.0,travel/range));
        if(confidence<.01)continue;
        float coverage;
        float depthSlope=b.z-a.z;
        float crossing=abs(depthSlope)>1.e-8?clamp((depth-a.z)/depthSlope,before,end):samplePosition;
        vec2 projected=((mix(a.xy,b.xy,crossing))*.5+.5)*vec2(extent);
        // A depth-compliant sample alone is not enough at the hull
        // silhouette. Fade weak, single-texel hits toward the fallback.
        vec3 color=nativeOceanReadScene(projected,pixel,extent,depth,pixelLength*roughness*roughness*.036,coverage);
        confidence*=smoothstep(.08,.75,coverage);
        if(confidence<.01)continue;
        return NativeOceanScreenHit(color,travel,confidence,-height);
    }
    return result;
}

#endif
