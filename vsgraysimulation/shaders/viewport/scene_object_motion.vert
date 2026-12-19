#version 450
layout(location=0) in vec3 position;
layout(push_constant) uniform Camera {mat4 projection; mat4 modelView;} camera;
layout(set=0,binding=4) uniform Object {mat4 previousClip; vec4 flags;} object;
layout(location=0) out vec4 previous;
void main() {
    vec4 local=vec4(position,1.);
    gl_Position=camera.projection*camera.modelView*local;
    previous=object.previousClip*local;
}
