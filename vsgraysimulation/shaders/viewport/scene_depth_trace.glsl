#ifndef VSGRAYSIM_SCENE_DEPTH_TRACE
#define VSGRAYSIM_SCENE_DEPTH_TRACE

struct DepthTraceHit {
    ivec2 pixel;
    float depth;
    bool found;
};

// The reduction partitions each source level with integer floor boundaries.
// Map the pixel and the cell bounds through that same partition, including
// odd extents. A normalized UV lookup can address the wrong cell on resize.
ivec2 depthMipCell(ivec2 size, ivec2 pixel, int level, out ivec2 low, out ivec2 high) {
    int tile = 1<<level;
    if (all(equal(size&(tile-1),ivec2(0)))) {
        low = (pixel>>level)<<level;
        high = low+tile;
        return pixel>>level;
    }
    for (int i=1; i<=level; ++i)
        pixel = ((pixel+1)*max(ivec2(1),size>>i)-1)/max(ivec2(1),size>>(i-1));
    low = pixel;
    high = pixel+1;
    for (int i=level; i>0; --i) {
        ivec2 previous = max(ivec2(1),size>>(i-1));
        ivec2 current = max(ivec2(1),size>>i);
        low = low*previous/current;
        high = high*previous/current;
    }
    return pixel;
}

DepthTraceHit traceSceneDepthBounded(sampler2D sceneDepth, sampler2D pyramid, vec4 startClip, vec4 endClip,
                                    int maxSteps, int maxPixelDistance, float depthTolerance, int maxMip) {
    DepthTraceHit miss = DepthTraceHit(ivec2(-1),0.,false);
    if (startClip.w<=0. || endClip.w<=0.) return miss;
    ivec2 size = textureSize(sceneDepth,0);
    vec3 a = startClip.xyz/startClip.w;
    vec3 b = endClip.xyz/endClip.w;
    vec2 start = (.5+.5*a.xy)*vec2(size);
    vec2 delta = .5*(b.xy-a.xy)*vec2(size);
    if (any(lessThan(start,vec2(0.))) || any(greaterThanEqual(start,vec2(size))) ||
        max(abs(delta.x),abs(delta.y))<1.e-6) return miss;

    ivec2 direction = ivec2(sign(delta));
    vec2 stride = 1./max(abs(delta),vec2(1.e-7));
    ivec2 pixel = ivec2(start);
    ivec2 first = pixel;
    ivec2 last = ivec2(floor(start+delta));
    float entry = 0.;
    int coarse = 0;
    if (maxMip>0 && max(abs(delta.x),abs(delta.y))>=8.) {
        int preferred = all(equal(size&7,ivec2(0))) ? 3 : all(equal(size&3,ivec2(0))) ? 2 : 1;
        for (int level=4; level<=maxMip; ++level) {
            if (any(notEqual(size&((1<<level)-1),ivec2(0)))) break;
            preferred=level;
        }
        coarse = min(min(preferred,maxMip),textureQueryLevels(pyramid)-1);
    }
    ivec2 occupiedLow=ivec2(0), occupiedHigh=ivec2(0);
    for (int i=0; i<maxSteps && entry<1.; ++i) {
        if (any(lessThan(pixel,ivec2(0))) || any(greaterThanEqual(pixel,size))) break;
        ivec2 crossed = abs(pixel-first);
        if (crossed.x+crossed.y>=maxPixelDistance) break;
        vec2 exitEdge = mix(start-vec2(pixel), vec2(pixel+1)-start, greaterThan(direction,ivec2(0)))*stride;
        if (direction.x==0) exitEdge.x=2.;
        if (direction.y==0) exitEdge.y=2.;
        if (coarse>0 && (any(lessThan(pixel,occupiedLow)) || any(greaterThanEqual(pixel,occupiedHigh)))) {
            ivec2 low, high;
            ivec2 tile = depthMipCell(size,pixel,coarse,low,high);
            vec2 tileEdge = mix(start-vec2(low), vec2(high)-start, greaterThan(direction,ivec2(0)))*stride;
            if (direction.x==0) tileEdge.x=2.;
            if (direction.y==0) tileEdge.y=2.;
            float tileExit = min(1.,min(tileEdge.x,tileEdge.y));
            float farDepth = min(mix(a.z,b.z,entry),mix(a.z,b.z,tileExit));
            float nearest = texelFetch(pyramid,tile,coarse).r;
            // Reverse Z: a nonempty cell is also safe to skip when even its
            // nearest opaque sample is farther away than the whole ray span.
            if (nearest==0. || nearest<farDepth-depthTolerance-2.e-7) {
                if (tileExit>=1.) break;
                ivec2 next = ivec2(floor(start+delta*tileExit));
                next = clamp(next,low,high-1);
                if (tileEdge.x<=tileEdge.y) next.x = direction.x>0 ? high.x : low.x-1;
                else next.y = direction.y>0 ? high.y : low.y-1;
                pixel = next;
                entry = tileExit;
                continue;
            }
            occupiedLow=low;
            occupiedHigh=high;
        }
        float exit = min(1.,min(exitEdge.x,exitEdge.y));
        float atEntry = mix(a.z,b.z,entry), atExit = mix(a.z,b.z,exit);
        float sampleDepth = texelFetch(sceneDepth,pixel,0).r;
        if (sampleDepth>0. && sampleDepth>=min(atEntry,atExit)-depthTolerance &&
            sampleDepth<=max(atEntry,atExit)+depthTolerance)
            return DepthTraceHit(pixel,sampleDepth,true);
        if (exit>=1. || pixel==last) break;
        if (exitEdge.x<=exitEdge.y) pixel.x+=direction.x;
        else pixel.y+=direction.y;
        entry = exit;
    }
    return miss;
}

DepthTraceHit traceSceneDepth(sampler2D sceneDepth, sampler2D pyramid, vec4 startClip, vec4 endClip,
                             int pixelBudget, float depthTolerance, bool hierarchical) {
    return traceSceneDepthBounded(sceneDepth,pyramid,startClip,endClip,pixelBudget,pixelBudget,
        depthTolerance,hierarchical?3:0);
}

#endif
