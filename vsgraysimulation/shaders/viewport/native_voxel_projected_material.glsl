vec3 solidVisibleNormal(vec3 normal,vec3 geometryNormal,vec3 viewDirection) {
    if(dot(normal,geometryNormal)<0.0)normal=-normal;
    float facing=dot(normal,viewDirection);
    if(facing>=.001)return normal;
    // Keep the shading normal on the contour's visible side. Rotating it
    // toward the contour avoids a 180-degree normal flip at grazing angles.
    float towardFace=clamp((.001-facing)/max(.001,dot(geometryNormal,viewDirection)-facing),0.0,1.0);
    return unitOr(mix(normal,geometryNormal,towardFace),geometryNormal);
}

vec4 solidProjectedNormalFootprint(ivec2 pixel,ivec2 extent,NativePackedSolidHit center,uint rgba,
                                   vec3 ray,vec3 geometry,vec3 shading,vec3 filtered,
                                   float cellSize,float pixelSpan,float paintFilter,inout vec3 base) {
    // At fine voxel sizes a whole pixel can span several contour cells. Use
    // their existing ray hits so the shading footprint follows the viewport.
    // Compare receiver-relative positions, avoiding subtraction of two
    // large world positions high above the terrain.
    const ivec2 offsets[4]=ivec2[4](ivec2(-1,0),ivec2(1,0),ivec2(0,-1),ivec2(0,1));
    vec4 material=unpackUnorm4x8(center.surface);
    vec4 color=unpackUnorm4x8(rgba);
    vec3 anchor=ray*center.distance;
    float tolerance=max(.25*cellSize,.24*pixelSpan);
    uint interfaceKind=(center.surface>>24u)&(contour|glassInterface);
    if(dot(shading,filtered)<0.)shading=-shading;
    vec3 sum=filtered;
    float total=1.0;
    vec3 paintSum=vec3(0),paintLow=vec3(1),paintHigh=vec3(0),paintMean=vec3(0);
    int paintTaps=0;
    for(int sampleIndex=0;sampleIndex<4;++sampleIndex) {
        ivec2 pixelAt=pixel+offsets[sampleIndex];
        if(any(lessThan(pixelAt,ivec2(0)))||any(greaterThanEqual(pixelAt,extent)))continue;
        NativePackedSolidHit tap=solidHitAt(pixelAt,extent.x);
        if(tap.instancePlusOne!=center.instancePlusOne||
           ((tap.surface>>24u)&(contour|glassInterface))!=interfaceKind)continue;
        vec3 faceAt=nativeDecodeSolidNormal(tap.geometricNormal);
        float alignment=dot(geometry,faceAt);
        if(alignment<=.92)continue;
        vec2 uv=(vec2(pixelAt)+.5)*(1./vec2(view.frame.xy));
        vec3 directionAt=nativeSolidCameraDirection(uv,view.inverseClip,view.eye.xyz);
        vec3 delta=fma(directionAt,vec3(tap.distance),-anchor);
        float separation=max(abs(dot(delta,geometry)),abs(dot(delta,faceAt)));
        if(separation>=tolerance)continue;
        vec4 materialAt=unpackUnorm4x8(tap.surface);
        float weight=.75*smoothstep(.92,.99,alignment)*(1.0-smoothstep(.4*tolerance,tolerance,separation));
        weight*=1.0-smoothstep(.07,.18,abs(materialAt.g-material.g));
        weight*=1.0-smoothstep(.10,.22,abs(materialAt.r-material.r));
        if(weight<=0.0)continue;
        uint rgbaAt=nativeReadSolidCell(tap.cellIndex).rgba;
        vec4 colorAt=unpackUnorm4x8(rgbaAt),colorDelta=abs(colorAt-color);
        if(paintFilter>0.0&&weight>.34&&colorDelta.a<.025) {
            paintLow=min(paintLow,colorAt.rgb);
            paintHigh=max(paintHigh,colorAt.rgb);
            paintMean+=colorAt.rgb;
            paintSum+=nativeSolidCellAlbedo(rgbaAt);
            ++paintTaps;
        }
        weight*=1.0-smoothstep(.12,.26,max(max(colorDelta.r,colorDelta.g),max(colorDelta.b,colorDelta.a)));
        vec3 normalAt=nativeDecodeSolidNormal(tap.shadingNormal);
        if(dot(normalAt,filtered)<0.)normalAt=-normalAt;
        weight*=smoothstep(.50,.88,dot(shading,normalAt));
        sum+=weight*normalAt;
        total+=weight;
    }
    if(paintTaps>=3) {
        // A narrow luminance speck should not dominate a pixel on matte
        // paint. Require neighboring consensus and leave paint boundaries,
        // strong markings and the raw albedo diagnostic intact.
        float count=float(paintTaps);
        vec3 spread=paintHigh-paintLow,delta=abs(paintMean/count-color.rgb);
        float disagreement=max(spread.r,max(spread.g,spread.b));
        float outlier=max(delta.r,max(delta.g,delta.b));
        float support=(1.0-smoothstep(.035,.085,disagreement))*smoothstep(.024,.078,outlier)*
            (1.0-smoothstep(.10,.20,outlier));
        base=mix(base,paintSum/count,.55*paintFilter*support);
    }
    vec3 moment=sum/total;
    return vec4(unitOr(moment,filtered),.50*max(0.0,1.0-length(moment)));
}

#ifndef NATIVE_SOLID_GLASS
// Only corrected LDR paint is packed. Keep two tag bits clear so that
// white cannot collide with the untouched-albedo sentinel.
uint solidPackPaint(vec3 paint) {
    uvec3 rgb=uvec3(round(sqrt(clamp(paint,0.,1.))*1023.));
    return rgb.x|(rgb.y<<10u)|(rgb.z<<20u);
}
vec3 solidUnpackPaint(uint paint) {
    vec3 rgb=vec3(uvec3(paint,paint>>10u,paint>>20u)&1023u)/1023.;
    return rgb*rgb;
}
// Same receiver fit on the full-rate compute path and on the uncached
// diagnostic path. Preserve raw paint for the albedo layer and photo UVs.
void solidFilterMaterial(ivec2 pixel,ivec2 extent,NativePackedSolidHit packedHit,SolidCell material,
    uint instance,NativeSolidHit hit,vec3 rayDirection,vec3 geometryNormal,vec3 direction,
    float groundFootprint,float specularStrength,bool texturedSurface,float projectedWeight,
    float pixelSpan,uint layer,inout vec3 base,inout vec3 orm,inout vec3 normal,inout float normalVariance) {
        float cellSize=uintBitsToFloat(hit.ids.w);
        vec3 position=hit.worldDepth.xyz;
        // As a curved part rolls through grazing view, its projected voxel
        // size can cross the filter width. Fade the shading, not the geometry.
        float resolvedCell=cellSize/max(1.e-5,groundFootprint);
        float footprintWeight=max(1.0-smoothstep(.50,.58,orm.y),smoothstep(.58,.72,resolvedCell));
        // Photo charts use the fitted normal for close matte shading.
        // The screen-footprint filter below still stabilizes small contours.
        bool photoMatte=texturedSurface&&specularStrength==0.0&&orm.z==0.0&&orm.y>=.65;
        if(footprintWeight>0.0&&!photoMatte) {
            vec4 footprint=solidLocalShadingFootprint(material.rgba,packedHit.surface,instance,position,
                hit.geometryNormal,hit.normalSurface.xyz,orm.y,specularStrength);
            vec3 filteredNormal=unitOr(mix(hit.normalSurface.xyz,footprint.xyz,footprintWeight),geometryNormal);
            normal=solidVisibleNormal(filteredNormal,geometryNormal,direction);
            orm.y=sqrt(sqrt(mix(pow(orm.y,4.0),pow(footprint.w,4.0),footprintWeight)));
        }
        // A pixel can straddle a normal discontinuity even when the voxel
        // itself is resolved. Integrate the remaining screen-space variance
        // on glossy contours, including grazing views of painted metal.
        float specularFilter=0.;
        if(((packedHit.surface>>24u)&contour)!=0u && (specularStrength>0. || orm.z>0.)) {
            float gloss=1.-smoothstep(.27,.53,orm.y);
            specularFilter=gloss*mix(.44,.82,1.-abs(dot(normal,direction)));
        }
        float screenWeight=max(projectedWeight,specularFilter);
        if(screenWeight>0.0) {
            float paintFilter=0.0;
            if(layer<=3u&&!texturedSurface)
                paintFilter=projectedWeight*smoothstep(.49,.64,orm.y)*(1.0-smoothstep(.12,.32,orm.z));
            vec4 footprint=solidProjectedNormalFootprint(pixel,extent,packedHit,material.rgba,rayDirection,
                hit.geometryNormal,hit.normalSurface.xyz,normal,cellSize,pixelSpan,paintFilter,base);
            normal=solidVisibleNormal(unitOr(mix(normal,footprint.xyz,screenWeight),geometryNormal),
                geometryNormal,direction);
            normalVariance+=screenWeight*footprint.w;
        }
}
#endif
