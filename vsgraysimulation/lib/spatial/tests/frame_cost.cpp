// Optional CPU microbenchmark, deliberately outside CTest. Keep both call
// boundaries identical to measure the cost of rebuilding a grid transform.
#include <vsgraysim/spatial/Geodesy.h>
#include <vsgraysim/core/Diagnostics.h>
#include <algorithm>
#include <cstdio>
#include <vector>

namespace {
using namespace vsgraysim::spatial;
using Vec=glm::dvec3;
#if defined(__GNUC__) || defined(__clang__)
#define FRAME_COST_NOINLINE __attribute__((noinline))
#else
#define FRAME_COST_NOINLINE
#endif
FRAME_COST_NOINLINE Vec convert(const GeoAnchor& a,const Vec& p) {return localToECEF(a,p);}
FRAME_COST_NOINLINE Vec convert(const LocalFrame& f,const Vec& p) {return f.toECEF(p);}
#undef FRAME_COST_NOINLINE

template<class Frame>
double batch(const Frame& frame,const std::vector<Vec>& points,std::vector<Vec>& out) {
    vsgraysim::core::Stopwatch timer;
    for(std::size_t i=0;i<points.size();++i)out[i]=convert(frame,points[i]);
    return timer.milliseconds();
}
}

int main() {
    const GeoAnchor anchor{-42.42,173.69,13.,37.};
    const LocalFrame frame(anchor);
    std::vector<Vec> points(65536),x(points.size()),y(points.size());
    for(int i=0;i<65536;++i)points[i]={i%256-128.,double(i%27),i/256-128.};
    std::vector<double> raw,cached;
    for(int i=0;i<23;++i) {
        if(i%2) {
            raw.push_back(batch(anchor,points,x));
            cached.push_back(batch(frame,points,y));
        } else {
            cached.push_back(batch(frame,points,y));
            raw.push_back(batch(anchor,points,x));
        }
        if(x!=y)return 1;
    }
    std::sort(raw.begin(),raw.end());
    std::sort(cached.begin(),cached.end());
    std::printf("65536 points, 23 repeats, median per batch, per-point setup %.4f ms, cached frame %.4f ms, exact match\n",
                raw[11],cached[11]);
}
