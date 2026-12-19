#version 450
layout(push_constant) uniform Camera {mat4 projection;mat4 modelView;} camera;
layout(set=0,binding=0) uniform Terrain {
    vec4 advection,sun,moon,properties;
    mat4 frame;
    vec4 eyeAtmosphere,horizonTurbidity,display,zenithContext,workingRegion,marine,geometryLighting;
} terrain;
layout(location=0) in vec3 position;
layout(location=1) in vec3 normalENU;
layout(location=2) in vec2 texcoord;
layout(location=0) out vec3 normalECEF;
layout(location=1) out vec3 positionECEF;
layout(location=2) out vec2 uv;
layout(location=3) out vec3 viewPosition;
layout(location=4) flat out vec3 viewSun;
layout(location=5) flat out vec3 viewMoon;
layout(location=6) out vec3 localPosition;
void main() {
    positionECEF=(terrain.frame*vec4(position,1)).xyz;
    normalECEF=mat3(terrain.frame)*normalENU;
    uv=texcoord;
    vec4 view=camera.modelView*vec4(position,1);
    viewPosition=view.xyz;
    localPosition=position;
    viewSun=vec3(0.);
    viewMoon=vec3(0.);
    if(terrain.geometryLighting.x>.5){
        mat3 earthToView=mat3(camera.modelView)*transpose(mat3(terrain.frame));
        viewSun=earthToView*terrain.sun.xyz;
        viewMoon=earthToView*terrain.moon.xyz;
    }
    gl_Position=camera.projection*view;
}
