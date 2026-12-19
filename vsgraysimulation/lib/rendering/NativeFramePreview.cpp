#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::render {
std::vector<uint8_t> nativeSrgbPreview(const NativeVoxelFrame& frame,float exposure) {
    return nativeSrgbPreview(frame,exposure,{});
}

std::vector<uint8_t> nativeSrgbPreview(const NativeVoxelFrame& frame,float exposure,
    std::span<const uint8_t> overlay) {
    const auto count=size_t(frame.extent.width)*frame.extent.height;
    if(!std::isfinite(exposure)||exposure<=0.f||frame.rgba.size()!=4*count||
       (!overlay.empty()&&overlay.size()!=4*count))
        throw std::invalid_argument("invalid native HDR frame or exposure");
    std::vector<uint8_t> rgb(3*count);
    for(size_t pixel=0;pixel<count;++pixel) {
        // Match scene_color.glsl, including its out-of-gamut highlight rolloff.
        std::array<float,3> x{};
        for(int c=0;c<3;++c)x[c]=std::clamp(frame.rgba[4*pixel+c]*exposure,0.f,65504.f);
        const float l=.2126f*x[0]+.7152f*x[1]+.0722f*x[2];
        const float curved=l*(2.51f*l+.03f)/(l*(2.43f*l+.59f)+.14f);
        const float scale=curved/std::max(l,1.e-6f);
        const float peak=std::max({x[0],x[1],x[2]})*scale;
        const float rolloff=peak>1.f?(peak-1.f)/peak:0.f;
        for(int c=0;c<3;++c) {
            float mapped=std::clamp(std::lerp(x[c]*scale,curved,rolloff),0.f,1.f);
            if(!overlay.empty())mapped=(overlay[4*pixel+c]+(255.f-overlay[4*pixel+3])*mapped)/255.f;
            const float srgb=mapped<=.0031308f?12.92f*mapped:1.055f*std::pow(mapped,1.f/2.4f)-.055f;
            rgb[3*pixel+c]=uint8_t(std::lround(std::clamp(srgb,0.f,1.f)*255.f));
        }
    }
    return rgb;
}

}
