#include <vsgraysim/vegetation_runtime/WoodyPlant.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::vegetation {
namespace {
constexpr float tau=6.28318530718f;
Point operator+(Point a,Point b){return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
Point operator-(Point a,Point b){return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
Point operator*(Point a,float f){return {a[0]*f,a[1]*f,a[2]*f};}
Point cross(Point a,Point b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
Point unit(Point a) {
    return a*(1.f/std::max(.00001f,std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2])));
}
Point radial(float angle){return {std::cos(angle),0,std::sin(angle)};}
constexpr Point up{0,1,0};
struct Growth {
    uint32_t state;
    PlantMesh mesh;
    const SpeciesProfile& form;
    float rand() {
        state^=state<<13;state^=state>>17;state^=state<<5;
        return float(state>>8)*(1.f/16777216.f);
    }
    void limb(Point a,Point b,float r,float tip,unsigned sides) {
        const auto dir=unit(b-a);
        const auto u=unit(cross(dir,std::abs(dir[1])>.9f?Point{1,0,0}:up)), v=cross(dir,u);
        auto first=uint32_t(mesh.vertices.size());
        for(unsigned i=0;i<=sides;++i) {
            const float t=i*tau/sides;
            auto n=u*std::cos(t)+v*std::sin(t);
            mesh.vertices.push_back({a+n*r,n,-1.f,0,float(i)/sides});
            mesh.vertices.push_back({b+n*tip,n,-1.f,0,float(i)/sides});
            if(i==sides)break;
            auto j=first+2*i,k=j+2;
            mesh.indices.insert(mesh.indices.end(),{j,k,k+1,j,k+1,j+1});
        }
    }
    void leaf(Point base,float angle,float length,float tint,bool distant) {
        const auto d=radial(angle), side=radial(angle+tau*.25f);
        length*=form.leafLength;
        const auto span=d*length+up*(length*(rand()-.38f-form.droop));
        const auto across=side*(length*form.leafWidth*(.19f+.21f*rand()))+up*(length*(.26f*rand()-.13f));
        const auto n=unit(cross(across,span)+up*(.08f*length*length));
        auto start=uint32_t(mesh.vertices.size());
        auto vertex=[&](Point p,float bend,float fold){
            mesh.vertices.push_back({p,unit(n+side*fold),tint,bend,fold==0?.5f:fold<0?0.f:1.f});
        };
        vertex(base,0,0);
        vertex(base+span*.41f-across,.35f,-.34f);
        vertex(base+span*.48f+across,.42f,.34f);
        vertex(base+span-up*(.15f*length),1,0);
        if(distant)mesh.indices.insert(mesh.indices.end(),{start,start+1,start+2,start+1,start+3,start+2});
        else {
            vertex(base+span*.45f+up*(.075f*length),.4f,0);
            vertex(base+span*.76f-across*.66f-up*(.045f*length),.74f,-.24f);
            vertex(base+span*.76f+across*.66f-up*(.045f*length),.74f,.24f);
            for(unsigned i:{0u,1u,4u,4u,1u,5u,4u,5u,3u,4u,3u,6u,4u,6u,2u,0u,4u,2u})mesh.indices.push_back(start+i);
        }
    }
};
}

PlantMesh growPlant(uint32_t seed,float base,bool shrub,bool distant,Species species) {
    if(!(base>=0&&base<.95f))throw std::invalid_argument("invalid crown base");
    if(shrub)species=Species::Scrub;
    const auto& form=speciesLibrary.at(size_t(species));
    const bool pine=species==Species::Pine;
    Growth g{seed|1u,{},form};
    const float depth=1.f-base;
    const float phase=g.rand()*tau;
    const Point lean=radial(phase)*(pine?.014f:.041f+.075f*g.rand());
    auto stem=[&](float t){return lean*(t*t)+up*t+radial(phase+1.78f)*(.027f*std::sin(t*5.1f)*t);};
    const float radius=form.stem;
    // One continuous bark surface from the lower bole into the soil.
    // Lobes broaden, curve and merge below grade. Use identical root and
    // crown random streams at both tessellation levels.
    if(!shrub) {
        struct Rib { float angle, amplitude, width, twist, tip, bend, fall, taper; };
        std::array<Rib,7> ribs;
        for(unsigned i=0;i<ribs.size();++i) {
            ribs[i]={phase+tau*(i+.63f*g.rand())/ribs.size(),.76f+1.54f*g.rand(),
                     .12f+.16f*g.rand(),.48f*(g.rand()-.5f),.15f+.77f*g.rand(),
                     .31f*(g.rand()-.5f),.53f+.73f*g.rand(),.8f+.6f*g.rand()};
        }
        const unsigned sides=distant?21:70;
        const float top=std::max(.004f,base*.68f);
        const float scale=std::min(.11f,top*.78f);
        const std::array<float,9> levels={-.038f,-.012f,0.f,.056f*scale,.14f*scale,
                                        .29f*scale,.53f*scale,scale,top};
        const auto first=uint32_t(g.mesh.vertices.size());
        for(unsigned row=0;row<levels.size();++row) {
            float y=levels[row];
            float t=std::clamp(1.f-y/std::max(.0001f,scale),0.f,1.f);
            for(unsigned i=0;i<=sides;++i) {
                float angle=-tau*(i%sides)/sides;
                float lobe=0;
                for(const auto& rib:ribs) {
                    float a=angle-rib.angle-t*rib.twist-t*t*t*rib.bend;
                    float arc=(1.f-std::cos(a))/(rib.width*rib.width);
                    float rise=std::pow(t,3.f*rib.taper)*(.35f+.65f*std::exp(-std::max(0.f,y)*105.f*rib.fall));
                    lobe+=rib.amplitude*std::exp(-arc)*rise*(1.f+rib.tip*std::clamp(-y*34.f,0.f,1.f));
                }
                auto p=stem(y)+radial(angle)*(radius*(1.f+t*t*.31f+lobe));
                g.mesh.vertices.push_back({p,{},-1.f,0.f,float(i)/sides});
            }
        }
        const auto vertex=[&](unsigned row,unsigned i){return first+row*(sides+1)+i;};
        for(unsigned row=0;row<levels.size();++row)for(unsigned i=0;i<=sides;++i) {
            auto j=vertex(row,i);
            auto& v=g.mesh.vertices;
            Point along=v[vertex(row,(i+1)%sides)].position-v[vertex(row,(i+sides-1)%sides)].position;
            Point rise=v[vertex(std::min(row+1,unsigned(levels.size()-1)),i)].position-
                       v[vertex(row?row-1:0,i)].position;
            v[j].normal=unit(cross(unit(along),unit(rise)));
            if(row+1<levels.size()&&i<sides) {
                auto k=vertex(row+1,i);
                g.mesh.indices.insert(g.mesh.indices.end(),{j,j+1,k+1,j,k+1,k});
            }
        }
    }
    // Separate random streams keep main forks and stem identical across LODs.
    const unsigned rings=form.tiers;
    for(unsigned i=0;i<rings;++i) {
        const float f=float(i)/rings,next=float(i+1)/rings;
        float lower=std::max(.004f,base*.68f);
        float y=lower+f*(.94f-lower);
        float end=lower+next*(.94f-lower);
        if(!i&&shrub){
            g.limb(stem(-.032f),stem(.022f),radius*1.56f,radius*1.13f,distant?8:14);
            g.limb(stem(.022f),stem(y),radius*1.16f,radius,distant?8:14);
        }
        g.limb(stem(y),stem(end),radius*(1.f-.92f*f),radius*(1.f-.92f*next),distant?5:8);
        const auto branchSeed=g.state;
        const float angle=phase+i*2.399963f+.43f*g.rand();
        const auto out=radial(angle);
        float spread=form.spread*(.26f+.164f*g.rand())*(pine?1.f-.83f*f:
            species==Species::Willow?std::sqrt(1.f-f*f*f):std::sqrt(1.f-f*f));
        Point elbow=stem(y)+radial(angle+.57f*(g.rand()-.5f))*(spread*.47f)
                    +up*((base+depth*(.12f+.72f*f)-y)*(.22f+.61f*g.rand()));
        Point tip=out*spread+up*(base+depth*(.067f+.71f*f+.146f*g.rand()))+lean*(.45f*f);
        if(pine){
            elbow=stem(y)+out*(spread*.48f)-up*.012f;
            tip=stem(y)+out*spread+up*(.048f*g.rand()-.014f);
        }
        const float width=radius*(.53f-.28f*f);
        g.limb(stem(y),elbow,width,width*.73f,5);
        g.limb(elbow,tip,width*.73f,width*.28f,4);
        const auto nextState=g.state;
        for(unsigned j=0;j<6;++j) {
            g.state=(branchSeed^(j+1)*0x7feb352du)|1u;
            float side=(j%2?1.f:-1.f);
            const auto fork=elbow+(tip-elbow)*(.08f+.16f*j);
            const auto lateral=radial(angle+side*(.58f+1.06f*g.rand()));
            auto endFork=fork+lateral*(.075f+.074f*g.rand())+up*(depth*(.09f+.17f*g.rand()));
            if(pine)endFork=fork+(endFork-fork)*(.81f-.47f*f);
            if(species==Species::Willow)endFork[1]-=depth*(.145f-.25f*f);
            g.limb(fork,endFork,width*.39f,.0018f,3);
            const float tint=.17f+.62f*g.rand();
            for(unsigned k=0;k<(distant?3u:9u);++k) {
                const float theta=angle+k*2.39996f+g.rand();
                const auto joint=fork+(endFork-fork)*(.25f+.75f*g.rand());
                auto shoot=joint+radial(theta)*(.035f+.088f*g.rand())+up*(depth*(g.rand()-.26f)*.17f);
                if(species==Species::Willow)shoot[1]-=depth*(.11f+.18f*g.rand())*(1.f-1.35f*f);
                if(pine)shoot=joint+(shoot-joint)*(.96f-.48f*f);
                g.limb(joint,shoot,.0024f,.0007f,3);
                for(unsigned m=0;m<(distant?7u:pine?24u:18u);++m) {
                    const auto origin=joint+(shoot-joint)*(.21f+.79f*g.rand());
                    const float len=(.022f+.027f*g.rand())*(distant?2.69f:1.f)*(shrub?1.28f:1.f);
                    g.leaf(origin,theta+(pine?1.27f*std::sin(m*2.4f):m*2.39996f)+.7f*g.rand(),len,tint+.2f*(g.rand()-.5f),distant);
                }
            }
        }
        g.state=nextState;
    }
    // Fit the completed silhouette, including the terminal shoots, to the
    // observation. Correct normals with the inverse nonuniform scale.
    Point extent{};
    for(auto& v:g.mesh.vertices)for(unsigned i=0;i<3;++i)
        extent[i]=std::max(extent[i],std::abs(v.position[i]));
    for(auto& v:g.mesh.vertices) {
        for(unsigned i=0;i<3;++i) {
            float scale=(i==1?1.f:.5f)/extent[i];
            v.position[i]*=scale;
            v.normal[i]/=scale;
        }
        v.normal=unit(v.normal);
    }
    return std::move(g.mesh);
}
}
