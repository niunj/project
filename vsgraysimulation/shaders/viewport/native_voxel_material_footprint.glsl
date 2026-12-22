// Material-only filter shared by the cached compute path and direct resolve.
// Keep FP32 normals/roughness through the entire fit.
vec4 solidLocalShadingFootprint(uint rgba,uint surface,uint instance,vec3 position,
                               vec3 geometryNormal,vec3 shadingNormal,float roughness,float specularStrength) {
    SolidInstance object=view.instances[instance];
    float cellSize=object.originCell.w;
    vec3 local=((object.inversePose*vec4(position,1.0)).xyz-object.originCell.xyz)/cellSize;
    vec3 centres=local-.5;
    ivec3 low=ivec3(floor(centres));
    // A glossy curved panel has nearly linear normal variation locally.
    // Hermite interpolation flattens every cell centre and produces a
    // periodic ripple in the reflection. Preserve linear slopes on paint.
    float gloss=1.-smoothstep(.32,.60,roughness);
    vec3 f=fract(centres);
    vec3 fraction=mix(smoothstep(vec3(0),vec3(1),f),f,gloss);
    ivec3 dimensions=ivec3(object.dimensions.xyz);
    ivec3 brickDimensions=(dimensions+brickSide-1)/brickSide;
    vec3 geometry=unitOr(transpose(mat3(object.pose))*geometryNormal,vec3(0,1,0));
    vec3 shading=unitOr(transpose(mat3(object.pose))*shadingNormal,geometry);
    vec3 color=unpackUnorm4x8(rgba).rgb;
    float metal=unpackUnorm4x8(surface).g;
    vec3 sum=vec3(0);
    float total=0.0,alphaSquared=0.0;
    for(int z=0;z<=1;++z)for(int y=0;y<=1;++y)for(int x=0;x<=1;++x) {
        ivec3 corner=ivec3(x,y,z),tap=low+corner;
        if(!inside(tap,dimensions))continue;
        vec3 blend=mix(1.0-fraction,fraction,notEqual(corner,ivec3(0)));
        float weight=blend.x*blend.y*blend.z;
        if(weight<.0001)continue;
        ivec3 brick=tap/brickSide;
        uint entry=nativeVoxelBrickOffset(object.dimensions.w,brickDimensions,brick);
        uint address=nativeVoxelCellAddress(entry,nativeVoxelCellOffset(tap-brick*brickSide));
        if(address==vacantBrick)continue;
        SolidCell sampleCell=nativeReadSolidCell(address);
        uint flags=sampleCell.surface>>24;
        if((flags&occupied)==0u||(flags&glassInterface)!=0u||
            ((flags&thinInterface)!=0u&&(flags&contour)==0u))continue;
        vec3 sampleFace=unitOr(unpackSnorm4x8(sampleCell.normal).xyz,geometry);
        weight*=smoothstep(.62,.92,dot(geometry,sampleFace));
        if((flags&contour)!=0u) {
            float distance=abs(dot(sampleFace,local-(vec3(tap)+.5))-sampleCell.plane/cellSize);
            weight*=1.0-smoothstep(.26,.76,distance);
        }
        vec3 sampleNormal=unitOr(unpackSnorm4x8(sampleCell.shadingNormal).xyz,sampleFace);
        if(dot(sampleNormal,sampleFace)<0.0)sampleNormal=-sampleNormal;
        weight*=smoothstep(.30,.75,dot(shading,sampleNormal));
        vec2 sampleMaterial=unpackUnorm4x8(sampleCell.surface).rg;
        vec3 colorDelta=abs(unpackUnorm4x8(sampleCell.rgba).rgb-color);
        weight*=1.0-smoothstep(.10,.28,max(max(colorDelta.r,colorDelta.g),colorDelta.b));
        weight*=1.0-smoothstep(.05,.16,abs(sampleMaterial.g-metal));
        weight*=1.0-smoothstep(.10,.24,abs(sampleMaterial.r-roughness));
        weight*=1.0-smoothstep(.06,.22,abs(nativeSolidSpecularStrength(sampleCell.shadingNormal)-specularStrength));
        sum+=sampleNormal*weight;
        alphaSquared+=pow(sampleMaterial.r,4.0)*weight;
        total+=weight;
    }
    if(total<.0001)return vec4(shadingNormal,roughness);
    vec3 moment=sum/total;
    // Variance at the receiver broadens the lobe instead of increasing its
    // peak. Reject other materials/interfaces without moving the surface.
    float confidence=smoothstep(.08,.40,total);
    float glossy=1.0-smoothstep(.42,.58,roughness);
    float variance=.50*max(0.0,1.0-length(moment));
    float area=mix(pow(roughness,4.0),alphaSquared/total+variance,confidence*glossy);
    // Matte skins also need continuous normals; preserve more of the
    // authored slope as the gloss lobe becomes broad.
    vec3 localNormal=unitOr(mix(shading,moment,confidence*mix(.60,1.0,glossy)),shading);
    return vec4(unitOr(transpose(mat3(object.inversePose))*localNormal,shadingNormal),sqrt(sqrt(area)));
}
