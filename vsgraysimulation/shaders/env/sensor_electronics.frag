// sensor_electronics.frag —— 红方信号级 · 电子学段 (P3→P4)。
// 输入: raw 探测器电子图 (IR: b1 单通道 r=归一电子; TV: rgb=归一三色)。
// 处理: AGC (32×32 网格采样 + 直方图分位拉伸) → ADC 量化 → Gamma。
//       TV 波段 (ub.band.z=λc μm < 0.8) 锚 = max(P95, 参考白) + ACES filmic
//       逐通道压缩 (§12.4 昼夜倒置修复); IR 单通道灰度窗下限由探测器噪声决定。
#version 460

layout(set = 0, binding = 0) uniform SensorUBO { mat4 vp; vec4 cam; vec4 env;
    vec4 band; vec4 optics; vec4 det; vec4 det2; vec4 elec; } ub;
layout(set = 0, binding = 1) uniform sampler2D inTex;
#ifdef SENSOR_SHARED_AGC
layout(set = 0, binding = 2) uniform sampler2D agcBounds;
#endif

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

const vec3 LUMA_W = vec3(0.2126, 0.7152, 0.0722);   // BT.709 亮度权值

// P0 辐亮度 → raw 归一电子域 (sensor_detector.frag detConvert 线性主链同式,
// 不含 PSF/渐晕空间重分布 —— 分位锚是全局统计, 空间重分布不影响量级)。
float rawOfL(float L) {
    const float PI = 3.14159265;
    const float E_PH = 6.62607015e-34 * 2.99792458e8 / (max(ub.band.z, 0.1) * 1e-6);
    const float fnum = max(ub.optics.x, 0.5);
    const float pitchM = ub.det2.y * 1e-6;
    const float tInt = max(ub.det.y, 1e-6);
    return L * PI / (4.0 * fnum * fnum) * pitchM * pitchM * tInt / E_PH * ub.det.x
         / max(ub.det.w * 1000.0, 1.0);
}

// Flat-field correction for thermal displays. Apply the same calibrated
// gain to the signal and its noise estimate, including the AGC samples.
// P3 still records the actual lens falloff and full-well clipping.
vec3 displaySample(vec2 uv) {
    vec3 raw = texture(inTex,uv).rgb;
    if(ub.band.z<.8)return raw;
    vec2 ray = (uv*2.-1.) * vec2(ub.cam.w,1.) * ub.cam.z;
    float cos2 = 1./(1.+dot(ray,ray));
    float gain = 1./max(.25,1.-ub.optics.w*(1.-cos2*cos2));
    return raw*gain;
}

void main() {
    // TV 判别: band.z = λc (μm), 可见光波段 < 0.8 (192B UBO 约束下的波段标识)
    const bool isTV = ub.band.z < 0.8;
    const vec3 W = isTV ? LUMA_W : vec3(1.0, 0.0, 0.0);

#ifdef SENSOR_SHARED_AGC
    vec4 bounds = texelFetch(agcBounds, ivec2(0), 0);
    float x_lo = bounds.r, x_hi = bounds.g;
    float center = bounds.b, knee = bounds.a;
#else
    // ---- AGC: 网格统计 min/max → 直方图 → 分位拉伸 ----
    const int GRID = 32;
    const int BINS = 256;
    float center=0., knee=0.;
    float mn = 1e9, mx = -1e9, sigmaSum = 0.0;
    for (int y = 0; y < GRID; ++y)
        for (int x = 0; x < GRID; ++x) {
            vec2 uv = (vec2(float(x), float(y)) + 0.5) / float(GRID);
            vec3 rawSample=displaySample(uv);
            float v=dot(rawSample,W);
            if(!isTV)sigmaSum+=rawSample.b;
            mn = min(mn, v); mx = max(mx, v);
        }
    float range = max(mx - mn, 1e-6);

    uint hist[256];
    for (int i = 0; i < 256; ++i) hist[i] = 0u;
    for (int y = 0; y < GRID; ++y)
        for (int x = 0; x < GRID; ++x) {
            vec2 uv = (vec2(float(x), float(y)) + 0.5) / float(GRID);
            float v = dot(displaySample(uv), W);
            int idx = int(clamp((v - mn) / range * float(BINS), 0.0, float(BINS - 1)));
            hist[idx]++;
        }

    float total = float(GRID * GRID);
    // 下分位 bin → x_lo
    float acc = 0.0; float x_lo = mn, x_hi = mx;
    for (int i = 0; i < BINS; ++i) {
        acc += float(hist[i]);
        if (acc >= total * ub.det2.w) {          // det2.w = agcLo (0.002)
            x_lo = mn + (float(i) + 0.5) / float(BINS) * range;
            break;
        }
    }

    if (isTV) {
        // TV 彩色链锚 (昼夜倒置修复 §12.4):
        //   x_hi = max(P95 直方图, 参考白 raw)。
        //   P95 (min(elec.x, 0.95)) 排除太阳盘/耀斑核心 (<5% 极亮尾) 对增益的
        //   压制 —— 正午帧不再被太阳盘 (辐亮度 ≈ 天空×2000) 压黑;
        //   参考白 = 1.0 W/m²/sr 的 raw 换算兜底真夜帧 —— 夜帧亮端 ≈ 2×夜天
        //   辐亮度, 纯帧内分位锚必把夜天拉满, 参考白与场景无关 → 夜天回归暗夜;
        //   多云帧 P95 (云亮端) ≫ 参考白 → AGC 场景自适应保留。
        acc = 0.0;
        for (int i = 0; i < BINS; ++i) {
            acc += float(hist[i]);
            if (acc >= total * min(ub.elec.x, 0.95)) {
                x_hi = mn + (float(i) + 0.5) / float(BINS) * range;
                break;
            }
        }
        x_hi = max(x_hi, rawOfL(1.0));
        // Reserve a toe below the darkest percentile rather than forcing
        // an entire dark airframe to digital black. Preserve a zero black input.
        x_lo = max(0.,x_lo-.045*max(0.,x_hi-x_lo));
    } else {
        acc = 0.0;
        for (int i = 0; i < BINS; ++i) {
            acc += float(hist[i]);
            if (acc >= total * ub.elec.x) {      // elec.x = agcHi (0.998)
                x_hi = mn + (float(i) + 0.5) / float(BINS) * range;
                break;
            }
        }
    }
    // Raw IR B carries estimated noise sigma in electrons. On uniform
    // surfaces do not stretch detector noise across the entire display.
    if(!isTV){
        float sigmaDn=sigmaSum/(total*max(ub.det.w*1000.,1.));
        // Center the P4 tone curve on the background median. Limit the
        // slope in noise units, keeping the conversion monotone on both sides.
        acc=0.;
        for(int i=0;i<BINS;i++){
            acc+=float(hist[i]);
            if(acc>=.5*total){center=mn+(float(i)+.5)*range/float(BINS);break;}
        }
        // A nearly uniform cold sky can occupy most of the histogram.
        // Measure the separated foreground distribution on the same RAW
        // samples. No scene labels, range mask or true temperatures enter AGC.
        float subject=0.;
        if(ub.band.z>2.5 && range>48.*sigmaDn) {
            float cold=0.;
            for(int i=0;i<10;++i)cold+=float(hist[i]);
            float rest=total-cold;
            if(cold>.25*total && rest>.025*total) {
                float count=0., low=0., middle=0., high=0.;
                for(int i=10;i<BINS;++i){
                    count+=float(hist[i]);
                    float code=(float(i)+.5)/float(BINS);
                    if(count<rest*.08)low=code;
                    if(count<rest*.50)middle=code;
                    if(count<rest*.99)high=code;
                }
                subject=smoothstep(.12,.32,low)*smoothstep(.25,.42,cold/total)*
                        smoothstep(.025,.065,rest/total);
                float pad=max(.1*(high-low)*range,6.*sigmaDn);
                x_lo=mix(x_lo,mn+low*range-pad,subject);
                x_hi=mix(x_hi,mn+high*range+pad,subject);
                center=mix(center,mn+middle*range,subject);
            }
        }
        float width=max(x_hi-x_lo,24.*sigmaDn);
        float mid=.5*(x_hi+x_lo);
        x_lo=mid-.54*width;
        x_hi=mid+.54*width;
        center=clamp(center,x_lo,x_hi);
        knee=max(mix(7.,4.,subject)*sigmaDn,mix(.04,.026,subject)*width);
    }
    x_lo = min(x_lo, x_hi - 1e-6);
#endif

#ifdef SENSOR_AGC_STATS
    outColor = vec4(x_lo, x_hi, center, knee);
#else
    // ---- ADC 量化 (adcBits) + Gamma, 逐通道 ----
    float levels = exp2(clamp(ub.det2.z, 4.0, 16.0));
    float gamma = 1.0 / max(ub.elec.y, 0.01);

    if (isTV) {
        // 逐通道归一 → Narkowicz ACES filmic 近似: 高光平滑压缩 (耀斑核心
        // 渐近饱和无削顶硬边), 低端 toe 提升暗部; 逐通道应用 (ACES 惯例,
        // 高光去饱和为胶片特性)。替换旧线性 luma-gain (太阳盘/夜帧双向拉偏)。
        // Mild, bounded compensation for the configured optical PSF. Reduce
        // gain near the noise floor and at silhouettes to avoid ringing.
        vec2 texel=1./ub.elec.zw;
        vec3 signal=texture(inTex,vUv).rgb;
        vec3 surround=vec3(0.);
        const vec2 axis[4]=vec2[](vec2(1,0),vec2(-1,0),vec2(0,1),vec2(0,-1));
        for(int i=0;i<4;i++)
            surround+=.25*texture(inTex,clamp(vUv+axis[i]*texel,.5*texel,1.-.5*texel)).rgb;
        float well=max(ub.det.w*1000.,1.);
        float sigma=sqrt(max(0.,dot(signal,LUMA_W))*well+ub.det2.x*ub.det2.x)/well;
        float local=abs(dot(signal-surround,LUMA_W));
        float span=max(x_hi-x_lo,1.e-6);
        float gain=.65*clamp(ub.optics.z,0.,1.)*smoothstep(sigma,3.*sigma+1.e-8,local)
            *(1.-smoothstep(.04*span,.15*span,local));
        vec3 c = max(signal+gain*(signal-surround)-x_lo,vec3(0.0))/span;
        // Keep midtones below the filmic shoulder where ground texture is resolved.
        c*=.70;
        vec3 col = clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
        col = floor(col * levels) / levels;
        col = pow(col, vec3(gamma));
        outColor = vec4(col, 1.0);
    } else {
        // P4 only. Retain radiance, RAW and strong thermal edges.
        vec3 raw=displaySample(vUv);
        float sigma=max(1e-9,raw.b/max(ub.det.w*1000.,1.));
        float sum=0.,second=0.,weight=0.;
        vec2 texel=1./ub.elec.zw;
        // Accumulate noise-normalized differences for numerical stability.
        // Reject samples across thermal boundaries, then apply a local
        // Wiener estimate. Flat backgrounds get more averaging than edges.
        for(int y=-2;y<=2;y++)for(int x=-2;x<=2;x++){
            vec2 d=vec2(x,y);
            if(dot(d,d)>5.)continue;
            float neighbor=displaySample(clamp(vUv+d*texel,.5*texel,1.-.5*texel)).r;
            float delta=(neighbor-raw.r)/sigma;
            float w=(1.-smoothstep(3.,5.,abs(delta)))/(1.+.22*dot(d,d));
            sum+=w*delta;second+=w*delta*delta;weight+=w;
        }
        float mean=sum/max(weight,1.);
        float variance=max(0.,second/max(weight,1.)-mean*mean);
        float v=raw.r+sigma*mean*min(1.,1.25/max(variance,1.e-5));
        float scale=max(knee,1.e-8);
        float lo=asinh((x_lo-center)/scale);
        float hi=asinh((x_hi-center)/scale);
        float val=(asinh((v-center)/scale)-lo)/max(hi-lo,1.e-6);
        if (ub.band.z > 2.5) {
            // A small motor or vent can fall between histogram samples.
            // Give both tails a continuous slope instead of clipping every
            // sample beyond the percentiles to the same display code.
            const float toe=0.18;
            if (val<toe) val=toe*toe/(2.*toe-val);
            else if (val>1.-toe) val=1.-toe*toe/(val-1.+2.*toe);
        }
        val=clamp(val,0.,1.);
        val = floor(val * levels) / levels;
        val = pow(val, gamma);
        outColor = vec4(val, val, val, 1.0);
    }
#endif
}
