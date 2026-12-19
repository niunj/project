#version 450
layout(set=0,binding=3,std430) readonly buffer Values { uint data[]; };
layout(location=0) out uint measurement;
void main() {
    measurement=data[0]+uint(gl_FragCoord.x)+4*uint(gl_FragCoord.y);
}
