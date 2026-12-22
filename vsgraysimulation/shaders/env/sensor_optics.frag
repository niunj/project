// sensor_optics.frag —— 红方信号级 · 光学段 (P1→P2)。
// 输入: P1 入瞳前辐亮度 (b1)。输出: 焦平面辐亮度。
// 模型: 5×5 高斯 PSF (MTF 近似) + cos⁴ 渐晕 + 光学透过率。
#version 460

layout(set = 0, binding = 0) uniform SensorUBO { mat4 vp; vec4 cam; vec4 env;
    vec4 band; vec4 optics; vec4 det; vec4 det2; vec4 elec; } ub;
layout(set = 0, binding = 1) uniform sampler2D inTex;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

void main() {
    // Symmetric separable Gaussian sampled as a 5x5 product. Offset
    // units are detector pixels on both axes, independent of aspect.
    vec2 texel=1.0/ub.elec.zw;
    float sigma=ub.optics.z;
    vec3 L=texture(inTex,vUv).rgb;
    if(sigma>0.0){
        vec3 sum=vec3(0.);
        float norm=0.;
        float spacing=max(1.,sigma);
        for(int y=-2;y<=2;y++)for(int x=-2;x<=2;x++){
            vec2 delta=vec2(x,y)*spacing;
            float weight=exp(-.5*dot(delta,delta)/max(sigma*sigma,1e-8));
            sum+=texture(inTex,vUv+delta*texel).rgb*weight;
            norm+=weight;
        }
        L=sum/norm;
    }

    // Vertical half-angle and aspect specify the chief ray at each pixel.
    vec2 c = (vUv * 2.0 - 1.0) * vec2(ub.cam.w, 1.0);
    float theta = atan(length(c) * ub.cam.z);
    float vig = 1.0 - ub.optics.w * (1.0 - pow(cos(theta), 4.0));

    outColor = vec4(L * ub.optics.y * vig, 1.0);
}
