#ifndef VSGRAYSIM_DIRECTIONAL_SHADOW
#define VSGRAYSIM_DIRECTIONAL_SHADOW

const vec2 shadowDisk[8] = vec2[8](
    vec2(-.78,-.48),vec2(.61,-.70),vec2(.90,.23),vec2(-.35,.83),
    vec2(-.87,.36),vec2(.31,.52),vec2(.12,-.37),vec2(-.28,-.06));

float shadowDepthGap(texture2DArray depth,sampler nearest,ivec2 pixel,int layer,vec3 receiver,vec2 slope,ivec2 size) {
    pixel=clamp(pixel,ivec2(0),size-1);
    vec2 delta=(vec2(pixel)+.5)/vec2(size)-receiver.xy;
    return texelFetch(sampler2DArray(depth,nearest),ivec3(pixel,layer),0).r-
           receiver.z-dot(slope,delta);
}

float shadowBilinear(texture2DArray depth,sampler nearest,vec2 uv,int layer,vec3 receiver,vec2 slope,float bias,ivec2 size) {
    vec2 coordinate=uv*vec2(size)-.5;
    ivec2 base=ivec2(floor(coordinate));
    vec2 w=fract(coordinate);
    float a=step(bias,shadowDepthGap(depth,nearest,base,layer,receiver,slope,size));
    float b=step(bias,shadowDepthGap(depth,nearest,base+ivec2(1,0),layer,receiver,slope,size));
    float c=step(bias,shadowDepthGap(depth,nearest,base+ivec2(0,1),layer,receiver,slope,size));
    float d=step(bias,shadowDepthGap(depth,nearest,base+ivec2(1),layer,receiver,slope,size));
    return mix(mix(a,b,w.x),mix(c,d,w.x),w.y);
}

float directionalShadowCascade(texture2DArray depth,sampler nearest,int layer,vec3 receiver,mat4 toEye,
                               vec3 receiverNormal,float lightRadius,float minimumBiasMeters) {
    ivec2 size=textureSize(sampler2DArray(depth,nearest),0).xy;
    vec2 metersPerTexel=vec2(length(toEye[0].xyz),length(toEye[1].xyz))/vec2(size);
    float projectedTexel=max(metersPerTexel.x,metersPerTexel.y);
    float depthMeters=max(length(toEye[2].xyz),.001);
    float slopeDenominator=dot(receiverNormal,toEye[2].xyz);
    float incidence=abs(slopeDenominator)/depthMeters;
    if(incidence<.012)return 0.;
    vec2 slope=-vec2(dot(receiverNormal,toEye[0].xyz),dot(receiverNormal,toEye[1].xyz))/slopeDenominator;
    // A raster depth texel can straddle neighboring receiver triangles,
    // especially on sloping terrain under a low sun.
    float rasterBias=min(.065,.12*projectedTexel*(1.-incidence)/max(incidence,.08));
    float bias=(minimumBiasMeters+rasterBias)/depthMeters;
    float centre=shadowBilinear(depth,nearest,receiver.xy,layer,receiver,slope,bias,size);
    if(incidence<.075)return centre;
    // World-space blocker distances keep the penumbra independent of cascade scale.
    float search=clamp(.7/max(projectedTexel,.002),1.25,6.);
    float blockers=0.,gap=0.;
    for(int i=0;i<4;++i) {
        vec2 tap=receiver.xy+shadowDisk[i]*search/vec2(size);
        float delta=shadowDepthGap(depth,nearest,ivec2(tap*vec2(size)),layer,receiver,slope,size);
        if(delta>bias) {gap+=delta;blockers+=1.;}
    }
    if(blockers==0.)return centre;
    if(blockers==4.&&centre>=.999)return 1.;
    float penumbra=(gap/blockers)*depthMeters*lightRadius;
    float radius=clamp(penumbra/max(projectedTexel,.002),.45,8.);
    if(radius<.7)return centre;
    float occlusion=centre;
    for(int i=0;i<8;++i)
        occlusion+=shadowBilinear(depth,nearest,receiver.xy+shadowDisk[i]*radius/vec2(size),layer,receiver,slope,bias,size);
    return occlusion/9.;
}
#endif
