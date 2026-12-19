#ifndef NATIVE_VOXEL_CLOUD_COLUMN_GLSL
#define NATIVE_VOXEL_CLOUD_COLUMN_GLSL
#include "native_voxel_cloud_deep.glsl"
layout(set=0,binding=2) uniform sampler2D nativeCloudTransmittance;

// Explicit half-texel clamps keep hardware filtering within each square.
// The diffuse sky cone needs only the broad chart. The direct beam and
// volumetric medium additionally resolve the local column at the receiver.
vec4 nativeRegionalShadowTap(vec2 uv) {
    vec2 size=vec2(textureSize(nativeCloudTransmittance,0));
    return textureLod(nativeCloudTransmittance,clamp(uv*size.x,vec2(.5),vec2(size.x-.5))/size,0.);
}
vec4 nativeDiscTransmission(vec2 uv,vec2 a,vec2 b,float width,float row,vec2 size) {
    vec2 lo=vec2(.5,row+.5)/size,hi=lo+(width-1.)/size;
    vec2 p=(uv*width+vec2(0,row))/size;
    vec4 central=textureLod(nativeCloudTransmittance,clamp(p,lo,hi),0.);
    float visible=smoothstep(.35,1.35,length(a)*width);
    if(visible<=0.)return central;
    a*=width/size;b*=width/size;
    vec4 disc=textureLod(nativeCloudTransmittance,clamp(p+a,lo,hi),0.)+
              textureLod(nativeCloudTransmittance,clamp(p-a,lo,hi),0.)+
              textureLod(nativeCloudTransmittance,clamp(p+b,lo,hi),0.)+
              textureLod(nativeCloudTransmittance,clamp(p-b,lo,hi),0.);
    return mix(central,.25*disc,.8*visible);
}
float nativeCloudShadowTexel(vec2 projected) {
    vec4 w=voxelFrame.cloudShadowWindow;
    vec2 uv=abs((projected-w.xy)/w.z-.5);
    float span=nativeInnerShadowSpan(textureSize(nativeCloudTransmittance,0));
    float texel=w.z/float(textureSize(nativeCloudTransmittance,0).x);
    return max(uv.x,uv.y)<.5*span?texel/nativeShadowMagnification:texel;
}

vec2 nativeRegionalCloudColumn(vec3 worldPosition) {
    vec4 window=voxelFrame.cloudShadowWindow;
    vec3 sun=voxelFrame.sunDirection.xyz;
    if(window.z<=0.0||sun.y<=.04)return vec2(1.0,0.0);
    vec2 footprint=worldPosition.xz-(worldPosition.y-window.w)*sun.xz/sun.y;
    vec2 uv=(footprint-window.xy)/window.z;
    float edge=min(min(uv.x,uv.y),min(1.0-uv.x,1.0-uv.y));
    if(edge<=0.0)return vec2(1.0,0.0);
    float coverage=smoothstep(0.0,.065,edge)*smoothstep(.04,.13,sun.y);
    float cloudAltitude=dot(worldPosition-voxelFrame.cloudOrigin.xyz,voxelFrame.cloudUp.xyz);
    if(cloudAltitude>=voxelFrame.cloudUp.w)return vec2(1.,coverage);

    // Project the apparent solar radius onto the receiver. Average
    // visibility, not optical depth. Low sunlight stretches the penumbra
    // along the solar azimuth. Atlas filtering already covers one texel.
    float radius=max(0.,voxelFrame.cloudSun.w-cloudAltitude)*.00465/(sun.y*window.z);
    vec2 axis=length(sun.xz)>.0001?normalize(sun.xz):vec2(1,0);
    vec2 a=axis*radius/max(.13,sun.y)*.68;
    vec2 b=vec2(-axis.y,axis.x)*radius*.68;
    ivec2 size=textureSize(nativeCloudTransmittance,0);
    float span=nativeInnerShadowSpan(size);
    float margin=edge-.5*(1.-span);
    // Fade only in the overlap. Include the projected solar disk in
    // the guard band so it cannot reach an unrelated row.
    float guard=length(a)+1./(float(size.x)*nativeShadowMagnification);
    float blend=smoothstep(guard,guard+.12*span,margin);
    vec4 column=vec4(0);
    if(blend<1.)column=nativeDiscTransmission(uv,a,b,float(size.x),0.,vec2(size));
    if(blend>0.) {
        vec2 local=(uv-.5)/span+.5;
        vec4 fine=nativeDiscTransmission(local,a/span,b/span,float(size.y-size.x),float(size.x),vec2(size));
        column=mix(column,fine,blend);
    }
    return vec2(nativeDeepVisibility(column,cloudAltitude),coverage);
}

#endif
