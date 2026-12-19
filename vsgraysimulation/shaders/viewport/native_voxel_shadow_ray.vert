#version 450
// A single invocation rectangle covers one dirty virtual shadow page. All
// geometry comes from the sparse brick directory, no vertex buffer is bound.
layout(push_constant) uniform Page { mat4 inversePage; } page;
layout(location=0) noperspective out vec3 nearWorld;
layout(location=1) flat out vec3 raySpan;
layout(location=2) flat out uint caster;
void main() {
    vec2 uv=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);
    gl_Position=vec4(2.0*uv-1.0,1.0,1.0);
    // Directional cascades use affine, reverse-Z projection.
    nearWorld=(page.inversePage*gl_Position).xyz;
    raySpan=-page.inversePage[2].xyz;
    caster=gl_InstanceIndex;
}
