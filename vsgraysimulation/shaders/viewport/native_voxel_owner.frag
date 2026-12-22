#version 450
layout(location=4) flat in uint drawIndex;
#ifdef NATIVE_PRIMITIVE_OWNER
layout(location=0) out uvec2 owner;
void main() {owner=uvec2(drawIndex+1u,uint(gl_PrimitiveID));}
#else
layout(location=0) out uint owner;
void main() {owner=drawIndex+1u;}
#endif
