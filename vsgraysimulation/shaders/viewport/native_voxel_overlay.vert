#version 450

layout(location=0) in vec4 lineStartWidth;
layout(location=1) in vec4 lineEndSpace;
layout(location=2) in vec4 lineColor;

layout(push_constant) uniform OverlayCamera {
    mat4 clip;
    vec2 pixelSize;
} camera;

layout(location=0) noperspective out vec2 relativePixel;
layout(location=1) flat out vec4 color;
layout(location=2) flat out vec3 lineMetrics;

// Clip line endpoints to a homogeneous depth plane before expanding width.
bool clipDepth(inout vec4 a,inout vec4 b,float fa,float fb) {
    if(fa<0.0&&fb<0.0)return false;
    if(fa<0.0)a=mix(a,b,fa/(fa-fb));
    if(fb<0.0)b=mix(b,a,fb/(fb-fa));
    return true;
}

void main() {
    gl_Position=vec4(2,2,0,1);
    relativePixel=vec2(0);
    color=vec4(0);
    lineMetrics=vec3(0);
    bool screen=lineEndSpace.w>0.5;
    vec4 a,b;
    if(screen) {
        a=vec4(lineStartWidth.xy*camera.pixelSize*2.0-1.0,0.5,1.0);
        b=vec4(lineEndSpace.xy*camera.pixelSize*2.0-1.0,0.5,1.0);
    } else {
        a=camera.clip*vec4(lineStartWidth.xyz,1);
        b=camera.clip*vec4(lineEndSpace.xyz,1);
        if(!clipDepth(a,b,a.w-a.z,b.w-b.z)||!clipDepth(a,b,a.z,b.z)||min(a.w,b.w)<=0.0)return;
    }

    vec2 displacement=(b.xy/b.w-a.xy/a.w)*0.5/camera.pixelSize;
    float along=length(displacement);
    vec2 tangent=along>0.001?displacement/along:vec2(1,0);
    vec2 normal=vec2(-tangent.y,tangent.x);
    float radius=lineStartWidth.w*0.5;
    float padded=radius+1.0;
    const vec2 corners[6]=vec2[6](vec2(-1,-1),vec2(1,-1),vec2(-1,1),
                                 vec2(-1,1),vec2(1,-1),vec2(1,1));
    vec2 corner=corners[gl_VertexIndex];
    bool start=corner.y<0.0;
    vec4 position=start?a:b;
    position.xy+=2.0*camera.pixelSize*position.w*padded*(corner.x*normal+corner.y*tangent);
    gl_Position=position;
    relativePixel=vec2(corner.x*padded,start?-padded:along+padded);
    color=lineColor;
    lineMetrics=vec3(radius,along,float(screen));
}
