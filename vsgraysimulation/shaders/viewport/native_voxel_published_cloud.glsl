#include "native_voxel_published_field.glsl"
layout(set=0,binding=7) uniform sampler3D publishedOptics;

// Compact lighting detail has zero spatial mean in an unfiltered cell for any wind phase.
// It modulates scattered radiance only. The published liquid determines all optical weights.
float publishedDetail(vec3 grid,float phase,float stratiform) {
    vec3 f=fract(grid);
    vec3 envelope=sin(3.14159265*f);
    float w=envelope.x*envelope.y*envelope.z;
    float seed=6.2831853*fract(dot(floor(grid),vec3(.618034,.414214,.732051)));
    return w*w*sin(12.566371*f.x+mix(5.,1.,stratiform)*f.y+7.*f.z+seed-phase);
}

void integratePublishedCloud(inout NativeCloudVolume volume,vec2 span,vec3 origin,vec3 ray,
                             vec3 sun,vec3 direct,vec3 sky,float angularFootprint) {
    float cell=publishedCloud.originCell.w;
    // Keep the fine lattice for a nearby thin edge, but cap long cloud
    // columns.  The previous unbounded .8-cell march made a high/deep cloud
    // evaluate hundreds of samples per pixel and was the dominant cost of
    // the rain transition.  The published liquid/optics field remains the
    // authority; this only changes the reconstruction interval.
    float spanLength=max(0.,span.y-span.x);
    float nearby=clamp(1200.0/max(1200.0,spanLength),0.0,1.0);
    float spacing=mix(1.45,.86,nearby)*cell;
    int stepLimit=int(mix(80.0,144.0,nearby));
    int steps=clamp(int(ceil(spanLength/max(spacing,1.e-3))),1,stepLimit);
    float ds=(span.y-span.x)/float(steps);
    vec3 regime=nativeCloudWeatherProfile();
    float stratiform=smoothstep(.45,.9,voxelFrame.precipitation.w);
    float phase=nativeCloudSkyPhase(clamp(dot(ray,sun),-1.,1.),regime.y);
    bool cached=publishedCloud.liquidMax.w>0.;
    vec3 opticsSize=vec3(textureSize(publishedOptics,0));
    // Keep the original midpoint lattice; skip only optically empty prefixes and suffixes.
    if(publishedCloud.liquidMax.x<=publishedCloud.liquidMin.x)return;
    vec2 occupied=publishedBoxSpan(origin,ray,span.y,publishedCloud.liquidMin.xyz,publishedCloud.liquidMax.xyz);
    if(occupied.y<=occupied.x)return;
    int first=clamp(int(ceil((occupied.x-span.x)/ds-.5)),0,steps);
    int end=clamp(int(floor((occupied.y-span.x)/ds-.5))+1,0,steps);
    vec3 ground=nativeCloudGroundBounce();
    for(int i=first;i<end&&volume.transmittance>.002;++i) {
        float t=span.x+(float(i)+.5)*ds;
        vec3 p=origin+t*ray;
        vec3 grid=(p-publishedCloud.originCell.xyz)/cell;
        ivec3 brick=clamp(ivec3(floor(grid/float(publishedBrick))),ivec3(0),ivec3(opticsSize)-1);
        vec2 bounds=cached?texelFetch(publishedOptics,brick,0).ba:vec2(1,0);
        if(bounds.x==0.) {
            // Advance to the next face, retaining the original midpoint sequence.
            vec3 face=(vec3(brick)+step(vec3(0),ray))*float(publishedBrick);
            vec3 distance=vec3(1.e20);
            for(int axis=0;axis<3;++axis)if(abs(ray[axis])>1.e-7)
                distance[axis]=(face[axis]-grid[axis])*cell/ray[axis];
            float skip=min(distance.x,min(distance.y,distance.z));
            i+=clamp(int(floor(max(0.,skip/ds-.0001))),0,end-1-i);
            continue;
        }
        float sigma=publishedLiquid(p)*publishedMassExtinction;
        if(sigma<=0.)continue;
        // Filter out unresolved detail in both the pixel cone and the march interval.
        float band=1.-smoothstep(.08,.42,angularFootprint*t/cell);
        vec2 depths=cached?textureLod(publishedOptics,grid/(float(publishedBrick)*opticsSize),0.).rg:
            vec2(publishedDepth(p,sun,1.e6),publishedDepth(p,vec3(0,1,0),1.e6));
        float weight=volume.transmittance*(1.-exp(-sigma*ds));
        vec3 single;
        vec3 source=nativeCloudSourceComponents(depths.x,depths.y,sigma*35.,phase,direct,sky,
            ground,stratiform,1.,regime.xy,vec3(0),vec3(0),0.,single);
        float reach=min(2.*cell,1.12/sigma);
        vec4 optical=vec4(0);
        for(int k=0;k<4;++k) {
            float rho=publishedLiquid(p+reach*nativeEscapeAxis(k))*publishedMassExtinction;
            optical[k]=reach*(.25*sigma+.75*rho);
        }
        source=single+nativeCloudDiffuseTransport(max(vec3(0),source-single),sky,ground,ray,sun,depths,
                                                 nativeEscapeMoments(optical),1.,1.);
        // Integrate the bounded residual with two subcell samples. Extinction and
        // optical weight remain authoritative; this is unresolved lighting contrast.
        if(band>0.) {
            float windPhase=publishedCloud.liquidMin.w;
            vec3 offset=.25*ds/cell*ray;
            float detail=.5*(publishedDetail(grid-offset,windPhase,stratiform)+
                             publishedDetail(grid+offset,windPhase,stratiform));
            source*=1.+.24*band*(.45+.55*min(1.,bounds.y/sigma))*detail;
        }
        volume.radiance+=weight*source;
        volume.weightedDistance+=weight*t;
        volume.transmittance-=weight;
    }
}
