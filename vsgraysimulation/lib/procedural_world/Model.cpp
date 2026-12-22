#include <vsgraysim/procedural_world/Model.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::procedural {
namespace {
using F=Finish;
void validate(Point p) {
    for(float v:p)if(!(std::abs(v)<1.e6f))throw std::invalid_argument("invalid local position");
}
// Face local coordinates: x along facade, y up, z out.
struct Wall {
    const Hall& h;
    std::vector<Patch>& out;
    float c,s,sign;
    bool end;
    Point world(float x,float y,float z)const {
        float u=end?sign*(h.length*.5f+z):sign*x;
        float v=end?-sign*x:sign*(h.width*.5f+z);
        return {h.center[0]+c*u-s*v,h.center[1]+y,h.center[2]+s*u+c*v};
    }
    void panel(F f,float x,float y,float w,float height,float depth,float rise=0) const {
        out.push_back({f,{world(x,y,depth),world(x+w,y+rise,depth),
                          world(x+w,y+height+rise,depth),world(x,y+height,depth)}});
    }
    void box(F f,float x,float y,float w,float height,float back,float front,float rise=0)const {
        panel(f,x,y,w,height,front,rise);
        auto a=world(x,y,back), b=world(x+w,y+rise,back);
        auto d=world(x,y+height,back),e=world(x+w,y+height+rise,back);
        auto p=out.back().corners;
        out.push_back({f,{a,p[0],p[3],d}});
        out.push_back({f,{p[1],b,e,p[2]}});
        out.push_back({f,{d,p[3],p[2],e}});
        out.push_back({f,{a,b,p[1],p[0]}});
    }
    float grade(float x)const {
        float u=end?sign:sign*x/(h.length*.5f);
        float v=end?-sign*x/(h.width*.5f):sign;
        auto row=[&](int i){return std::lerp(h.ground[i],h.ground[i+1],.5f+.5f*u);};
        return std::lerp(row(0),row(2),.5f+.5f*v)-h.center[1];
    }
    void build()const {
        const float r=(end?h.width:h.length)*.5f,H=h.eaves;
        const int bays=std::max(2,int(std::round(2*r/h.moduleM)));
        const float step=2*r/bays;
        const float skirt=end?.33f:.14f;
        // A skirt drops below the sloping ground, never moving the slab.
        for(int i=0;i<bays;i++) {
            float x=-r+i*step;
            float bottom=std::min({grade(x),grade(x+step),-.12f})-.32f;
            box(F::Concrete,x,bottom,step-.012f,skirt-bottom,.02f,.15f);
            if(end)panel(F::Siding,x,skirt,step,H-skirt-.18f,.065f);
        }
        if(end) {
            const auto& pad=h.aprons[sign>0?1:0];
            if(pad.columns||pad.rows||!pad.heights.empty()||pad.depth!=0) {
                if(pad.columns<4||pad.columns>128||pad.rows<2||pad.rows>24||
                   pad.heights.size()!=(pad.columns+1)*(pad.rows+1)||!(pad.depth>0&&pad.depth<=15))
                    throw std::invalid_argument("invalid entrance strip");
                auto corner=[&](unsigned x,unsigned z,float offset=0.f) {
                    float y=pad.heights[z*(pad.columns+1)+x]-h.center[1];
                    if(!(std::abs(y)<25))throw std::invalid_argument("invalid entrance elevation");
                    return world(-r+2*r*x/pad.columns,y+.038f+offset,pad.depth*z/pad.rows);
                };
                // Continuous grade with independent slab UVs. Four by four
                // tessellation inside a slab follows the measured ground.
                for(unsigned z=0;z<pad.rows;z++)for(unsigned x=0;x<pad.columns;x++) {
                    float u=float(x%4)*.25f,v=float(z%4)*.25f;
                    out.push_back({F::Paving,{corner(x,z+1),corner(x+1,z+1),corner(x+1,z),corner(x,z)},
                                   {u,1-v-.25f,u+.25f,1-v}});
                    if(z+1==pad.rows)
                        out.push_back({F::Concrete,{corner(x,z+1,-.13f),corner(x+1,z+1,-.13f),
                                                    corner(x+1,z+1),corner(x,z+1)}});
                    for(unsigned edge:{0u,pad.columns})if(edge==x||edge==x+1) {
                        auto j=z+unsigned(edge!=0),k=z+unsigned(edge==0);
                        out.push_back({F::Concrete,{corner(edge,j,-.13f),corner(edge,k,-.13f),
                                                    corner(edge,k),corner(edge,j)}});
                    }
                }
            }
            // Raking bargeboards, eave trim and gable louvers.
            const float rise=std::min(1.6f,r*.14f);
            box(F::Flashing,-r-.19f,H-.10f,r+.19f,.19f,-.08f,.31f,rise);
            box(F::Flashing,0,H+rise-.10f,r+.19f,.19f,-.08f,.31f,-rise);
            box(F::Frame,-1.07f,H-.67f,2.14f,.64f,.08f,.23f);
            for(int j=0;j<4;j++)box(F::Flashing,-1.f,H-.61f+.14f*j,2,.055f,.22f,.32f);
            const float door=sign>0?r-2.48f:-r+1.f;
            box(F::Flashing,door-.30f,2.66f,2.08f,.13f,0,1.09f);
            for(float x:{door-.19f,door+1.61f})
                box(F::Frame,x,2.44f,.08f,.22f,.05f,.65f);
            box(F::Concrete,door-.2f,std::min(-.1f,grade(door)-.1f),1.88f,
                .105f-std::min(-.1f,grade(door)-.1f),.04f,1.14f);
            // Keep the existing service door clear of every mullion.
            float l=sign>0?-r+.7f:door+2.15f;
            float right=sign>0?door-.7f:r-.7f;
            if(right-l>2.2f) {
                int n=std::max(2,int(std::round((right-l)/1.6f)));
                float width=(right-l)/n, sill=H*.52f, glass=std::min(1.13f,H*.19f);
                box(F::Frame,l,sill-.09f,right-l,glass+.18f,.06f,.195f);
                for(int j=0;j<n;j++) {
                    float u=l+width*j;
                    panel(F::Glazing,u+.052f,sill,width-.104f,glass,.202f);
                    box(F::Flashing,u+.013f,sill,.036f,glass,.195f,.25f);
                }
                box(F::Flashing,l-.07f,sill-.13f,right-l+.14f,.08f,.06f,.31f);
                box(F::Flashing,l-.09f,sill+glass+.08f,right-l+.18f,.08f,.06f,.43f);
                box(F::Drain,l+.31f,.31f,.63f,.93f,.06f,.29f);
                for(int k=0;k<4;++k)panel(F::Frame,l+.37f,.94f+k*.056f,.49f,.018f,.301f);
            }
            for(float x:{-r+.28f,r-.44f}) {
                box(F::Flashing,x,.12f,.15f,H-.18f,.03f,.24f);
                for(float y=.64f;y<H-.1f;y+=1.7f)box(F::Frame,x-.02f,y,.19f,.06f,.22f,.27f);
            }
        } else {
            box(F::Flashing,-r-.12f,H-.14f,2*r+.24f,.21f,-.15f,.39f);
            box(F::Frame,-r,H-.32f,2*r,.14f,.06f,.33f);
            const int doors=std::max(1,int(std::nearbyint(h.length/15.f)));
            float span=h.length/doors;
            for(int i=0;i<doors;i++) {
                float x=-r+i*span;
                box(F::Flashing,x+.10f,skirt,.22f,H-skirt-.22f,.0f,.23f);
                panel(F::Shutter,x+.42f,skirt,span-.84f,H-skirt-1.84f,.102f);
                box(F::Frame,x+.42f,H-.66f,span-.84f,.08f,.14f,.40f);
            }
        }
    }
};
}

std::vector<Patch> envelope(const Hall& h) {
    validate(h.center);
    if(!(h.length>=h.width&&h.length<=300&&h.width>=6&&h.eaves>=3.5f&&h.eaves<=60&&
         h.moduleM>=1&&h.moduleM<=12&&std::isfinite(h.yawRadians)))
        throw std::invalid_argument("invalid industrial footprint");
    for(float y:h.ground)if(!(std::abs(y-h.center[1])<25))throw std::invalid_argument("invalid grade");
    std::vector<Patch> out;
    for(float sign:{1.f,-1.f})for(bool end:{true,false})
        Wall{h,out,std::cos(h.yawRadians),std::sin(h.yawRadians),sign,end}.build();
    return out;
}

std::vector<Patch> groundCluster(const Site& p) {
    validate(p.center);
    if(!(p.radius>=.02f&&p.radius<=6&&std::abs(p.dx)<4&&std::abs(p.dz)<4&&p.cover<=Cover::Root))
        throw std::invalid_argument("invalid ground cluster");
    std::vector<Patch> result;
    auto seed=p.seed;
    auto random=[&](){seed=seed*1664525u+1013904223u;return (seed>>8)*(1.f/16777216.f);};
    auto at=[&](float x,float z,float y){
        return Point{p.center[0]+x,p.center[1]+p.dx*x+p.dz*z+y,p.center[2]+z};
    };
    const bool root=p.cover==Cover::Root;
    const int count=root?4+int(3*random()):4;
    result.reserve(count*(root?20:5));
    for(int k=0;k<count;++k) {
        float yaw=6.283185f*(k+random())/count;
        float c=std::cos(yaw),s=std::sin(yaw),r=p.radius;
        if(root) {
            // Follow the local tangent plane, curving and tapering into the
            // ground. Start inside the measured crown's inferred trunk.
            float reach=r*(.44f+.51f*random()),bend=reach*(random()-.5f)*.50f;
            float radius=r*(.072f+.053f*random());
            auto ring=[&](float t) {
                float u=reach*t, v=bend*t*(1.4f-t)+.025f*reach*std::sin(t*8.f);
                float w=radius*(1.08f-.94f*t);
                float h=radius*(1.8f*std::exp(-5.f*t)+.60f-.94f*t*t);
                auto sample=[&](float offset,float rise) {
                    return at(c*u-s*(v+offset),s*u+c*(v+offset),rise);
                };
                return std::array{sample(-w,-radius*.68f),sample(-w*.74f,h-w*.39f),
                                  sample(0,h),sample(w*.71f,h-w*.45f),sample(w,-radius*.68f)};
            };
            auto previous=ring(0);
            float start=0;
            for(float t:{.12f,.28f,.52f,.77f,1.f}) {
                auto next=ring(t);
                for(unsigned j=0;j<4;++j) {
                    result.push_back({F::Bark,{previous[j],previous[j+1],next[j+1],next[j]},
                                      {.25f*j,1-t,.25f*(j+1),1-start}});
                }
                previous=next;
                start=t;
            }
            continue;
        }
        float length=r*(.54f+.58f*random()),w=length*.46f;
        float h=length*(.26f+.41f*random());
        float x=r*(random()-.5f)*1.75f, z=r*(random()-.5f)*1.75f;
        auto point=[&](float u,float v,float y){return at(x+c*u-s*v,z+s*u+c*v,y);};
        F f=p.cover==Cover::Firn?F::Ice:F::Stone;
        // Taper each ridge into the actual tangent plane. The bottom is buried.
        auto a=point(-.15f*length,-w,-h*.38f),b=point(-.15f*length,w,-h*.38f);
        auto d=point(length,-w*.46f,-h*.32f),e=point(length,w*.46f,-h*.32f);
        auto t=point(0,-w*.38f,h),u=point(0,w*.34f,h*.91f);
        auto v=point(length*.73f,w*.17f,h*.29f),q=point(length*.73f,-w*.15f,h*.38f);
        result.push_back({f,{t,u,v,q}});
        result.push_back({f,{a,b,u,t}});
        result.push_back({f,{b,e,v,u}});
        result.push_back({f,{e,d,q,v}});
        result.push_back({f,{d,a,t,q}});
    }
    return result;
}
}
