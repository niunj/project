// Short-segment Amanatides-Woo traversal. The grid origin is snapped in
// world space. Integrate foliage per metre and exclude endpoint emitters.
layout(set=0,binding=2) uniform sampler3D mediaGrid;
float localVisibility(vec3 p,vec3 delta,int from,int to){
    const float pitch=probePitch*.5;
    vec3 start=(p-screenFrame.worldOriginCount.xyz)/pitch;
    vec3 ray=delta/pitch;
    ivec3 cell=ivec3(floor(start)),stepDir=ivec3(sign(ray));
    vec3 stride=1./max(abs(ray),vec3(1.e-7));
    vec3 edge=mix(fract(start),1.-fract(start),greaterThan(ray,vec3(0)))*stride;
    edge=mix(edge,vec3(1.e8),equal(stepDir,ivec3(0)));
    float previous=0.,tau=0.;
    for(int step=0;step<64;++step){
        if(any(lessThan(cell,ivec3(0)))||any(greaterThanEqual(cell,lattice*2)))break;
        vec4 voxel=texelFetch(mediaGrid,cell,0);
        float t=min(1.,min(edge.x,min(edge.y,edge.z)));
        int wall=int(voxel.r)-1,tree=int(voxel.b)-1;
        if(wall>=0&&wall!=from&&wall!=to&&t>previous+1.e-6)return 0.;
        float own=(tree==from||tree==to)?voxel.a:0.;
        tau+=max(0.,voxel.g-own)*(t-previous);
        if(t>=1.)break;
        bvec3 advance=lessThanEqual(edge,vec3(t+1.e-6));
        cell+=ivec3(advance)*stepDir;
        edge+=mix(vec3(0.),stride,advance);
        previous=t;
    }
    return exp(-.54*length(delta)*tau);
}
