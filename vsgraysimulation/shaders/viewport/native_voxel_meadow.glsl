#ifndef NATIVE_VOXEL_MEADOW_GLSL
#define NATIVE_VOXEL_MEADOW_GLSL

// All three strata use the same advected fronts. Phases wrap at 2*pi,
// so use only integer multiples, including for the previous motion sample.
vec2 grassWindBend(vec4 wind,vec2 root,float leafSeed,float flexibility) {
    float strength=length(wind.xy);
    if(strength<.0001)return vec2(0);
    vec2 dir=wind.xy/strength,side=vec2(-dir.y,dir.x);
    float x=dot(root,dir),z=dot(root,side);
    float main=.91*x+.73*sin(.68*z+.17*x)-wind.z;
    float ripple=2.16*x+.86*sin(1.72*z-.35*x)-2.*wind.z;
    float front=.41*x+.93*sin(.39*z+.08*x)+.53*sin(.62*z-.25*x)-wind.z;
    float gust=.54+.31*sin(front)+.21*sin(main)+.14*sin(ripple)+.09*sin(.41*x+1.13*z-wind.z);
    float flutter=.12*sin(wind.w+6.2831853*leafSeed+2.6*z-3.2*x);
    return strength*flexibility*(dir*max(.04,gust)+side*(.14*sin(.68*x-.49*z-wind.z)+flutter));
}

#endif
