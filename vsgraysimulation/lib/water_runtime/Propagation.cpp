#include <vsgraysim/water_runtime/Propagation.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
namespace vsgraysim::water {
namespace {
constexpr int N=SurfaceField::side;
constexpr float dt=1.f/24.f;
float sat(float x){return std::clamp(x,0.f,1.f);}
float edge(float x){x=sat(x);return x*x*(3-2*x);}
uint32_t pack(float a){return uint32_t(std::lround(32767*std::clamp(a,-1.f,1.f)))&65535u;}
}
SurfaceSteps planSurface(const SurfaceClock& old,const SurfaceClock& now) {
    if(!now.active)return {};
    const double elapsed=now.seconds-old.seconds;
    const float dx=now.origin[0]-old.origin[0],dz=now.origin[1]-old.origin[1];
    // dx=0.5m, h<=5m. At 48 Hz the gravity Courant number is <=0.292 per axis.
    // A discontinuity starts from an incident sea with two seconds of spin-up.
    if(!old.active||old.anchor!=now.anchor||elapsed< -1.e-7||elapsed>.5||
       std::max(std::abs(dx),std::abs(dz))>=96.f||
       (old.origin==now.origin&&old.bottomVersion!=now.bottomVersion))
        return {96,1.f/48.f,true,{}};
    uint32_t steps=uint32_t(std::max(0.,std::ceil(elapsed*48.-1.e-6)));
    if(!steps&&(dx!=0||dz!=0))steps=1; // paused camera scroll, copy only
    return {steps,steps?float(std::max(0.,elapsed)/steps):0.f,false,
        {int(std::lround(2*dx)),int(std::lround(2*dz))}};
}
void SurfaceSimulation::setBottom(XZ origin,std::span<const float> depth,float cutoff) {
    if(depth.size()!=N*N)throw std::invalid_argument("water chart size");
    corner=origin;ready=false;active=false;jets.clear();
    grid.assign(N*N,{});next.resize(N*N);white.resize(N*N);
    // Distance to exposed shore, for datasets clipped at the water line.
    // This is a visual beach profile, never used for navigation.
    std::vector<float> d(N*N,100);
    for(int i=0;i<N*N;++i)if(depth[i]<=0)d[i]=0;
    for(int s:{1,-1})for(int n=0;n<N*N;++n) {
        int i=s==1?n:N*N-1-n;
        if(i/N==(i-s)/N&&i-s>=0&&i-s<N*N)d[i]=std::min(d[i],1+d[i-s]);
        if(i-N*s>=0&&i-N*s<N*N) {
            d[i]=std::min(d[i],1+d[i-N*s]);
            for(int dx:{-1,1})if(i%N+dx>=0&&i%N+dx<N)
                d[i]=std::min(d[i],1.414214f+d[i-N*s+dx]);
        }
    }
    for(int i=0;i<N*N;++i) {
        float h=depth[i];
        if(!std::isfinite(h)||(cutoff>0&&h>=cutoff-.02f))h=.18f+.22f*d[i];
        grid[i].depth=std::clamp(h,0.f,5.f);
        active|=h>0&&h<4.5f;
    }
}
void SurfaceSimulation::step(std::span<const Swell> waves,XZ flow,float breaking,bool start) {
    // Inject only resolved long waves. Retain the short spectral band in the renderer.
    for(auto& c:grid)c.source=0;
    for(auto& w:waves) {
        if(w.k>1.22f)continue;
        const float dx=w.k*w.x, dz=w.k*w.z;
        const float cs=std::cos(dx),sn=std::sin(dx);
        for(int z=0;z<N;z++) {
            double phase=dx*corner[0]+dz*(corner[1]+z)+w.phase-w.omega*(tick/24.);
            float a=w.amplitude*std::cos(phase),b=w.amplitude*std::sin(phase);
            for(int x=0;x<N;x++) {
                grid[z*N+x].source+=a;
                float v=a*cs-b*sn;b=b*cs+a*sn;a=v;
            }
        }
    }
    if(start){for(auto& c:grid){c.h=c.old=c.source;c.foam=0;}return;}
    // Conservative face flux g*h*grad(eta), reflective dry faces. h<=5m,
    // dx=1m, dt=1/24s, 2D Courant number < .42. Sponge at open boundaries.
    for(int i=0;i<N*N;i++) {
        int x=i%N,z=i/N;
        auto& c=grid[i];float h=c.depth;
        if(x==0||z==0||x==N-1||z==N-1||h<=0){next[i]=c.source;white[i]=0;continue;}
        float flux=0,wall=0;
        for(int j:{i-1,i+1,i-N,i+N}) {
            float b=grid[j].depth;
            flux+=2*h*b/(h+b)*(grid[j].h-c.h);
            wall+=b==0;
        }
        float rise=c.h-c.old;
        float boundary=edge((std::min({x,z,N-1-x,N-1-z})-1)/14.f);
        float weight=boundary*edge((5-h)/2.65f);
        float predicted=c.h+.988f*rise+(9.81f*dt*dt)*flux;
        float limit=.095f+.39f*h;
        float spill=edge((predicted+.7f*std::max(0.f,rise)-.30f*limit)/(.48f*limit));
        float impact=std::min(wall,1.f)*edge((predicted+.035f)/.17f);
        float energy=sat(breaking*(spill+impact)*edge(rise/.0125f))*weight;
        next[i]=std::lerp(c.source,std::clamp(predicted,-limit,limit)*(1-.055f*spill),weight);
        // Foam has its own residence time. Advect from the upwind neighbour.
        float f=c.foam;
        for(int k:{0,1}) {
            int step=k?N:1;
            float u=flow[k]-1.7f*(grid[i+step].h-grid[i-step].h);
            f=std::lerp(f,grid[i+(u<0?step:-step)].foam,sat(std::abs(u)*dt));
        }
        white[i]=std::lerp(.976f*f,1.f,.25f*energy);
        if(energy>.24f&&wall>0&&(i*17+tick)%5==0&&jets.size()<64) {
            float ax=grid[i+1].depth-grid[i-1].depth,az=grid[i+N].depth-grid[i-N].depth;
            float velocity=1.6f*energy/std::max(.01f,std::hypot(ax,az));
            jets.push_back({tick/24.,{{corner[0]+x,corner[1]+z,c.h,0},{ax*velocity,az*velocity,1.5f+3.3f*energy,energy}}});
        }
    }
    for(int i=0;i<N*N;i++){auto& c=grid[i];c.old=c.h;c.h=next[i];c.foam=white[i];}
}
void SurfaceSimulation::advance(SurfaceField& out,double seconds,float level,std::span<const Swell> waves,
        std::span<const Hull> hulls,XZ flow,float breaking,SurfaceOutput output) {
    if(!std::isfinite(seconds)||std::abs(seconds)>1.e13||!std::isfinite(level)||!std::isfinite(breaking))
        throw std::invalid_argument("invalid surface clock or datum");
    out.counts={};out.origin={corner[0],corner[1],float(std::remainder(seconds,4096.)),level};
    if(seconds<last-1.e-6)history.clear();
    if(seconds<last-1.e-6||seconds-last>1.5){jets.clear();ready=false;}
    last=seconds;
    if(waves.empty()){jets.clear();ready=false;}
    const bool gpu=output==SurfaceOutput::GpuInput;
    if(gpu) {
        // Upload only the bottom chart. No host-side integration or readback.
        ready=false;jets.clear();
        if(grid.size()!=N*N)throw std::logic_error("missing shallow water bottom chart");
        for(int i=0;i<N*N;++i)out.cells[i]=std::bit_cast<uint32_t>(grid[i].depth);
        out.counts[0]=active&&!waves.empty();
    } else if(active&&!waves.empty()) {
        int64_t target=int64_t(std::floor(seconds*24.+.0001));
        if(!ready){tick=target-48;step(waves,flow,breaking,true);ready=true;}
        while(tick<target){
            ++tick;
            while(!jets.empty()&&tick/24.-jets.front().first>1.1)jets.pop_front();
            step(waves,flow,breaking,false);
        }
        for(int i=0;i<N*N;i++) {
            auto& c=grid[i];
            out.cells[i]=pack(c.h-c.source)|(pack(c.foam)<<16);
        }
        out.counts[0]=1;
    }
    while(!history.empty()&&seconds-history.front().time>24.)history.pop_front();
    std::vector<Stamp> tips;
    for(auto& h:hulls) {
        if(out.counts[1]>=8||!(h.beam>0&&h.length>0&&h.draft>0))continue;
        auto [x,z]=h.center;auto [a,b]=h.axis;
        float norm=std::hypot(a,b);if(norm<.01f)continue;
        a/=norm;b/=norm;
        float speed=(h.velocity[0]-flow[0])*a+(h.velocity[1]-flow[1])*b;
        if(speed<0){speed=-speed;a=-a;b=-b;}
        if(!(speed>.25f))continue;
        int j=2*out.counts[1]++;
        out.hull[j]={x,z,a,b};out.hull[j+1]={h.length,h.beam,h.draft,speed};
        if(gpu) {
            const float bx=x+.44f*h.length*a-corner[0],bz=z+.44f*h.length*b-corner[1];
            if(bx>=-h.beam&&bx<N+h.beam&&bz>=-h.beam&&bz<N+h.beam)out.counts[0]|=2;
        }
        for(float side:{-1.f,1.f})for(float station:{.40f,.445f,.473f}) {
            float across=h.beam*side*(.5f-.43f*edge((station-.25f)*4));
            float v=std::min(5.5f,speed*.49f);
            out.spray[out.counts[3]++]={{x+a*h.length*station-b*across,z+b*h.length*station+a*across,.14f,-1},
                {-speed*.58f*a-b*side*v,-speed*.58f*b+a*side*v,v,sat(speed/9)}};
        }
        XZ point{x-.47f*h.length*a,z-.47f*h.length*b};
        Stamp now{h.id,seconds,point,h.beam,speed};
        // Keep an identity-matched ribbon even when the vessel stops or
        // leaves the scene. A teleport must never bridge unrelated coasts.
        auto previous=std::find_if(history.rbegin(),history.rend(),[&](auto& s){return s.id==h.id;});
        if(previous==history.rend()||seconds-previous->time>=.25-1.e-5)history.push_back(now);
        else if(seconds-previous->time>1.e-6)tips.push_back(now);
    }
    auto segment=[&](const Stamp& a,const Stamp& b) {
        double elapsed=a.time-b.time;
        if(elapsed<=0||elapsed>1.||std::hypot(a.point[0]-b.point[0],a.point[1]-b.point[1])>
            2*a.beam+2*a.speed*elapsed||out.counts[2]>=96)return;
        int k=2*out.counts[2]++;
        float t=float(seconds-a.time),s=float(seconds-b.time);
        out.trail[k]={a.point[0]+t*flow[0],a.point[1]+t*flow[1],b.point[0]+s*flow[0],b.point[1]+s*flow[1]};
        out.trail[k+1]={t,s,a.beam,b.speed};
    };
    for(auto it=history.rbegin();it!=history.rend()&&out.counts[2]<96;++it) {
        auto tip=std::find_if(tips.begin(),tips.end(),[&](auto& a){return a.id==it->id;});
        if(tip==tips.end())tips.push_back(*it);
        else {segment(*tip,*it);*tip=*it;}
    }
    for(auto& [birth,p]:jets) {
        if(out.counts[3]>=out.spray.size())break;
        auto& s=out.spray[out.counts[3]++];s=p;s.position[3]=float(seconds-birth);
    }
}
}
