#version 450

layout(push_constant) uniform Camera { mat4 projection; mat4 modelView; } camera;
layout(location=0) out vec3 boxPosition;
layout(location=1) flat out vec3 eye;

const vec3 corners[8]=vec3[8](
    vec3(-1,-1,0), vec3(1,-1,0), vec3(1,1,0), vec3(-1,1,0),
    vec3(-1,-1,1), vec3(1,-1,1), vec3(1,1,1), vec3(-1,1,1)
);
const int faces[36]=int[36](
    0,2,1, 0,3,2, 4,5,6, 4,6,7,
    0,1,5, 0,5,4, 1,2,6, 1,6,5,
    2,3,7, 2,7,6, 3,0,4, 3,4,7
);

void main() {
    boxPosition=corners[faces[gl_VertexIndex]];
    eye=inverse(camera.modelView)[3].xyz;
    gl_Position=camera.projection*camera.modelView*vec4(boxPosition,1.);
}
