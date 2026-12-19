#version 450

layout(push_constant) uniform NativeVoxelPush { mat4 cameraClip; mat4 pose; } voxelPush;
layout(location=0) in vec3 vertexPosition;

void main() {
    vec4 world=voxelPush.pose*vec4(vertexPosition,1.0);
    gl_Position=voxelPush.cameraClip*world;
}
