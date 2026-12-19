#version 450
layout(push_constant) uniform Camera { mat4 projection; mat4 modelView; } camera;
layout(location=0) in vec3 position;
layout(location=1) in vec2 atlasUV;
layout(location=2) in vec3 surfaceNormal;
layout(location=0) out vec2 uv;
layout(location=1) out vec3 normalECEF;
layout(location=2) out vec3 positionECEF;
layout(location=3) out vec3 viewDirection;
void main() {
    normalECEF=normalize(surfaceNormal);
    positionECEF=position;
    // OrbitalGlobe positions are expressed in the same chart as the camera
    // model-view.  The view is rigid, so recover the eye with the transpose
    // of its 3x3 rotation instead of calling a general 4x4 inverse for every
    // vertex.  This keeps the limb/phase path cheap at the 96×N orbital grid
    // resolution.
    vec3 translation=camera.modelView[3].xyz;
    vec3 eye=-vec3(dot(camera.modelView[0].xyz,translation),
                   dot(camera.modelView[1].xyz,translation),
                   dot(camera.modelView[2].xyz,translation));
    viewDirection=normalize(eye-position);
    uv=atlasUV;
    gl_Position=camera.projection*camera.modelView*vec4(position,1);
}
