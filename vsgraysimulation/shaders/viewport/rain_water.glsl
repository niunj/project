// Small rain impacts perturb only the optical surface normal. Jittered
// impacts overlap across cell boundaries and resolve into existing rain
// roughness once the ripple is smaller than the pixel footprint.
vec3 rainImpactHash(ivec2 cell,uint layer) {
    uvec2 q=uvec2(cell);
    uint bits=q.x*1597334677u^q.y*3812015801u^layer*2798796415u;
    bits=(bits^(bits>>16))*2246822519u;
    bits^=bits>>13;
    return vec3(uvec3(bits,bits>>10,bits>>20)&1023u)/1024.;
}
vec2 rainImpactSlope(vec2 point,float seconds,float strength,float footprint) {
    float resolved=1.-smoothstep(.035,.14,footprint);
    if(strength<=0.||resolved<=0.)return vec2(0);
    vec2 slope=vec2(0);
    for(uint layer=0u;layer<2u;++layer) {
        float span=layer==0u?.85:1.18;
        mat2 rotation=layer==0u?mat2(1.0):mat2(.80,.60,-.60,.80);
        vec2 tile=rotation*point/span+float(layer)*vec2(.43,.67);
        vec2 shifted=tile-.5;
        ivec2 base=ivec2(floor(shifted));
        vec2 fractional=fract(shifted);
        for(int y=0;y<2;++y)for(int x=0;x<2;++x) {
            ivec2 corner=ivec2(x,y);
            // With jitter up to .28 cell and support inside .38 cell,
            // only these four cells can contribute. No ring is cut at a
            // raster-cell boundary.
            vec2 nominal=fractional-vec2(corner);
            if(any(greaterThanEqual(abs(nominal),vec2(.66))))continue;
            ivec2 cell=base+corner;
            float offset=rainImpactHash(cell,layer).z*4.0;
            float cycle=mod(seconds+offset,256.0);
            float age=fract(cycle);
            if(age>=.76)continue;
            vec3 random=rainImpactHash(cell,layer+uint(floor(cycle))*3u);
            float probability=smoothstep(random.z,random.z+.22,sqrt(strength));
            if(probability<=0.0)continue;
            vec2 displacement=(nominal-(random.xy-.5)*.56)*span;
            float radius=length(displacement);
            if(radius>=.38*span)continue;
            float outward=(.17+.10*random.y)*age;
            float wavelength=.039+.043*random.x;
            float phase=(radius-outward)/wavelength;
            float lifetime=smoothstep(0.0,.10,age)*(1.0-smoothstep(.37,.76,age));
            float band=exp(-.72*phase*phase)*sin(6.2831853*phase)*(1.0-smoothstep(.28*span,.38*span,radius));
            slope+=probability*lifetime*band*(transpose(rotation)*displacement)/max(radius,.008)*(.060+.060*random.y);
        }
    }
    return slope*resolved;
}
