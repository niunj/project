#include "FacadeRelief.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <unordered_set>

namespace vsgraysim::terrain {
namespace {
using namespace render;
using Point=NativeVec3;
using UV=std::array<float,2>;
using Pages=std::array<NativeGeometryPage,5>;
enum Material { Wall, Trim, Pane, Door, Roof };
using Json=nlohmann::json;

void quad(NativeGeometryPage& page,const std::array<Point,4>& p,const std::array<UV,4>& uv={}) {
    Point n;
    for(int i=0;i<3;++i) {
        const int j=(i+1)%3,k=(i+2)%3;
        n[i]=(p[1][j]-p[0][j])*(p[3][k]-p[0][k])-(p[1][k]-p[0][k])*(p[3][j]-p[0][j]);
    }
    const auto length=std::hypot(n[0],n[1],n[2]);
    if(!(length>1.e-8f))throw std::invalid_argument("degenerate facade patch");
    for(auto& v:n)v/=length;
    const auto first=uint32_t(page.vertices.size());
    for(unsigned i=0;i<4;++i)page.vertices.push_back({p[i],n,uv[i]});
    for(auto i:{0,1,2,0,2,3})page.indices.push_back(first+i);
}

void buildRoofCaps(NativeGeometryPage& page,const Json& caps) {
    if(!caps.is_array()||caps.size()>2048)throw std::invalid_argument("invalid roof crease count");
    for(const auto& cap:caps) {
        const auto a=cap.at(0).get<Point>(),b=cap.at(1).get<Point>();
        const auto [left,right]=cap.at(2).get<UV>();
        const float dx=b[0]-a[0],dz=b[2]-a[2],span=std::hypot(dx,dz);
        if(!(span>=.55f&&span<750.f&&std::abs(left)<=2&&std::abs(right)<=2&&
             a[1]>.05f&&b[1]>.05f&&a[1]<250&&b[1]<250))
            throw std::invalid_argument("invalid roof crease");
        const auto point=[&](Point p,float s,float slope,float lift) {
            return Point{p[0]-dz*s/span,p[1]+s*slope+lift,p[2]+dx*s/span};
        };
        // Both wings follow the input planes. Raised ridge, recessed valley.
        const float seam=left>right?.067f:.011f,edge=left>right?.018f:.038f;
        const auto ca=point(a,0,0,seam),cb=point(b,0,0,seam);
        quad(page,{point(a,-.125f,left,edge),ca,cb,point(b,-.125f,left,edge)});
        quad(page,{ca,point(a,.125f,right,edge),point(b,.125f,right,edge),cb});
        // Rolled hem on each exposed side of the flashing. Follow the
        // individual plane rather than extruding into a pitched roof.
        for(float side:{-.125f,.125f}) {
            float slope=side<0?left:right;
            Point A=point(a,side,slope,edge),B=point(b,side,slope,edge);
            Point C=point(a,side,slope,.003f),D=point(b,side,slope,.003f);
            if(side>0)quad(page,{A,C,D,B});
            else quad(page,{A,B,D,C});
        }
        // Ridge lap flashing only on convex seams. Match the pitch of
        // each roof plane, and leave drainage valleys completely open.
        if(left>right)for(float pos=2.35f;pos<span-.12f;pos+=2.4f) {
            auto band=[&](float u,float v) {
                Point p;
                for(unsigned k=0;k<3;++k)p[k]=std::lerp(a[k],b[k],u/span);
                return point(p,v,v<0?left:right,(v==0?seam:edge)+.009f);
            };
            for(float l:{-.125f,0.f})
                quad(page,{band(pos,l),band(pos,l+.125f),band(pos+.085f,l+.125f),band(pos+.085f,l)});
        }
    }
}

// Extracted glTF parts retain UVs and topology. Normalise the bounding box
// once, including inverse-transpose normals, then instance in wall space.
std::shared_ptr<const NativeGeometryPage> modulePage(const Json& part) {
    const auto& rows=part.at("vertices");
    const auto& indices=part.at("indices");
    if(!rows.is_array()||rows.empty()||rows.size()>8192||!indices.is_array()||
       indices.empty()||indices.size()>32768||indices.size()%3)
        throw std::invalid_argument("invalid facade component size");
    auto page=std::make_shared<NativeGeometryPage>();
    Point lo{1.e9f,1.e9f,1.e9f},hi{-1.e9f,-1.e9f,-1.e9f};
    for(const auto& row:rows) {
        auto v=row.get<std::array<float,8>>();
        if(!std::all_of(v.begin(),v.end(),[](float x){return std::isfinite(x)&&std::abs(x)<1000;}))
            throw std::invalid_argument("invalid facade vertex");
        for(int i=0;i<3;++i){lo[i]=std::min(lo[i],v[i]);hi[i]=std::max(hi[i],v[i]);}
        page->vertices.push_back({{v[0],v[1],v[2]},{v[3],v[4],v[5]},{v[6],v[7]}});
    }
    for(auto& v:page->vertices) {
        auto& n=v.normal;
        for(int i=0;i<3;++i) {
            float extent=hi[i]-lo[i];
            if(extent<.0001f)throw std::invalid_argument("flat facade component");
            v.position[i]=(v.position[i]-lo[i])/extent;
            n[i]*=extent;
        }
        float length=std::hypot(n[0],n[1],n[2]);
        if(length<1.e-7f)throw std::invalid_argument("invalid facade normal");
        for(auto& value:n)value/=length;
    }
    page->indices=indices.get<std::vector<uint32_t>>();
    page->sphere=nativePageSphere(*page);
    validateNativeGeometryPage(*page);
    return page;
}

void buildWall(Pages& pages,const Json& w,uint32_t& room,std::vector<FacadeFitting>* fittings,bool extended,
               const std::string& lining,unsigned entranceStyle) {
    const auto a=w.at(0).get<Point>(),b=w.at(1).get<Point>();
    const auto [u,v,base,scale]=w.at(2).get<std::array<float,4>>();
    const auto length=std::hypot(b[0]-a[0],b[2]-a[2]);
    if(!(length>.05f&&length<500&&a[1]>.05f&&b[1]>.05f&&a[1]<250&&b[1]<250&&
         u>=0&&u<v&&v<=1&&base<=1&&scale<0&&base+scale*std::max(a[1],b[1])>=-.001f)||
         !w.at(3).is_array()||w.at(3).size()>48)throw std::invalid_argument("invalid facade wall");
    const float dx=(b[0]-a[0])/length,dz=(b[2]-a[2])/length;
    const auto at=[&](float s,float y,float d)->Point {
        return {a[0]+s*dx-d*dz,y,a[2]+s*dz+d*dx};
    };
    // Keep the existing material chart at the original metric scale. The
    // offset is the exterior lining thickness, not an offset to occupancy.
    constexpr float skin=.027f;
    // Integral UV bands carry distance to the sloping fascia (1/16 m)
    // and pane corners. Decode in the vertex shader, before interpolation.
    const auto band=[](float height){return 2.f*std::round(height*16.f);};
    quad(pages[Wall],{at(0,0,skin),at(length,0,skin),at(length,b[1],skin),at(0,a[1],skin)},
        {UV{u,base+band(a[1])},UV{v,base+band(b[1])},UV{v,base+scale*b[1]},UV{u,base+scale*a[1]}});
    const auto box=[&](Material m,float l,float r,float y,float h,float rear,float front,float rise=0.f) {
        auto& page=pages[m];
        Point p=at(l,y,front),q=at(r,y+rise,front),s=at(l,y+h,front),t=at(r,y+h+rise,front);
        Point A=at(l,y,rear),B=at(r,y+rise,rear),C=at(l,y+h,rear),D=at(r,y+h+rise,rear);
        quad(page,{p,q,t,s});quad(page,{A,p,s,C});quad(page,{q,B,D,t});
        quad(page,{s,t,D,C});quad(page,{A,B,q,p});
    };
    const auto fit=[&](unsigned style,float left,float right,float y,float height,float depth,float offset,float rise=0.f) {
        if(fittings->size()>=4096)throw std::invalid_argument("excessive facade modules");
        const auto origin=at(left,y,offset);
        float w=right-left;
        fittings->push_back({{dx*w,rise,dz*w,0, 0,height,0,0, -depth*dz,0,depth*dx,0,
                              origin[0],origin[1],origin[2],1},style});
    };
    const bool industrial=lining=="industrial sheet cladding";
    const bool home=lining=="painted weatherboard"||lining=="plaster";
    if(industrial||lining=="sheet cladding") {
        // Project metal ribs onto the actual wall. Split around openings,
        // including windows stacked above one another.
        const float pitch=industrial?.78f:1.05f;
        for(float x=.27f;x<length-.1f;x+=pitch) {
            float end=std::lerp(a[1],b[1],x/length)-.15f;
            std::vector<UV> holes;
            for(const auto& cut:w.at(3))
                if(cut.at(0).get<float>()-.08f<x&&x<cut.at(1).get<float>()+.08f)
                    holes.push_back({cut.at(2).get<float>()-.09f,cut.at(3).get<float>()+.09f});
            std::sort(holes.begin(),holes.end());
            float bottom=.22f;
            auto rib=[&](float h) {
                if(h>bottom+.08f)box(Roof,x-.024f,x+.024f,bottom,h-bottom,skin,industrial?.081f:.055f);
            };
            for(auto hole:holes){rib(std::min(end,hole[0]));bottom=std::max(bottom,hole[1]);}
            rib(end);
        }
        if(industrial&&length>5.f&&w.at(3).empty()&&std::min(a[1],b[1])>2.6f) {
            box(Roof,.04f,length-.04f,.12f,.17f,skin,.085f);
            for(float x=2.4f;x<length-1.f;x+=6.f) {
                float y=std::min(std::lerp(a[1],b[1],(x-.55f)/length),
                                 std::lerp(a[1],b[1],(x+.55f)/length))-1.03f;
                box(Door,x-.5f,x+.5f,y,.55f,skin,.061f);
                for(int j=0;j<6;++j)box(Trim,x-.51f,x+.51f,y+j*.089f,.033f,.061f,.129f);
            }
        }
    }
    if(extended&&!industrial&&length>.48f&&std::min(a[1],b[1])>.65f) {
        // Fit repeated mouldings to the slope. Reserve real opening
        // intervals at floor level and keep the cornice above the lintels.
        std::vector<UV> gaps;
        float clearance=.30f;
        const float slope=(b[1]-a[1])/length;
        for(const auto& cut:w.at(3)) {
            const float l=cut.at(0),r=cut.at(1),top=cut.at(3);
            if(!(l>=0&&r<=length&&r>l))continue;
            if(cut.at(4).get<bool>()||cut.at(2).get<float>()<.24f)gaps.push_back({l-.065f,r+.065f});
            clearance=std::min(clearance,a[1]+std::min(l*slope,r*slope)-top-.025f);
        }
        const auto bandParts=[&](float l,float r,bool upper) {
            if(r-l<.09f)return;
            int pieces=int(std::ceil((r-l)/3.6f));
            for(int i=0;i<pieces;i++) {
                float x=std::lerp(l,r,float(i)/pieces),end=std::lerp(l,r,float(i+1)/pieces);
                if(upper)fit(3,x,end,a[1]+x*slope-clearance,clearance-.118f,.122f,.028f,(end-x)*slope);
                else fit(4,x,end,.008f,.202f,.034f,.028f);
            }
        };
        if(clearance>.19f)bandParts(0,length,true);
        std::sort(gaps.begin(),gaps.end());
        float edge=.013f;
        for(auto gap:gaps) {
            bandParts(edge,gap[0],false);
            edge=std::max(edge,gap[1]);
        }
        bandParts(edge,length-.013f,false);
    }
    // A sloping fascia, soffit and drip lip follow the actual two roof heights.
    box(Trim,0,length,a[1]-.135f,.14f,-.022f,.205f,b[1]-a[1]);
    box(Trim,0,length,a[1]-.055f,.064f,.205f,.24f,b[1]-a[1]);
    // Inferred folded flashings, downpipe and casing use the real wall
    // endpoints, slope and opening intervals. Do not cut the original shell.
    if(length>1.f&&std::min(a[1],b[1])>.65f) {
        box(Trim,0,.064f,0,a[1]-.135f,skin,.061f);
        box(Trim,length-.064f,length,0,b[1]-.135f,skin,.061f);
        // The soffit joins the cladding to a folded drip edge. A short
        // inward return closes the exposed outside edge over the gutter.
        box(Roof,0,length,a[1]-.024f,.041f,.198f,.256f,b[1]-a[1]);
        box(Roof,0,length,a[1]-.078f,.054f,.243f,.256f,b[1]-a[1]);
        // Recess the trough rather than placing a bright strip over the roof.
        if(length>3.6f&&std::abs(a[1]-b[1])<.035f*length) {
            box(Trim,.004f,length-.004f,a[1]-.161f,.025f,.18f,.308f,b[1]-a[1]);
            box(Trim,.004f,length-.004f,a[1]-.142f,.089f,.289f,.308f,b[1]-a[1]);
            box(Trim,.004f,length-.004f,a[1]-.064f,.027f,.282f,.32f,b[1]-a[1]);
            const auto clear=[&](float x) {
                for(const auto& cut:w.at(3))
                    if(x>cut.at(0).get<float>()-.18f&&x<cut.at(1).get<float>()+.18f)return false;
                return true;
            };
            for(float x:{.21f,length-.21f}) {
                if(!clear(x))continue;
                const float top=std::lerp(a[1],b[1],x/length)-.149f;
                // An eight-sided tube with two tapered bends. The radius
                // and bracket offset stay constant in metres across sites.
                const auto tube=[&](float y0,float y1,float d0,float d1,float radius) {
                    const auto edge=[&](unsigned j,float y,float d) {
                        float angle=.7853981634f*float(j%8);
                        return at(x+radius*std::sin(angle),y,d+radius*std::cos(angle));
                    };
                    for(unsigned i=0;i<8;++i)
                        quad(pages[Trim],{edge(i,y0,d0),edge(i+1,y0,d0),edge(i+1,y1,d1),edge(i,y1,d1)});
                };
                tube(.057f,.13f,.176f,.098f,.045f);
                tube(.046f,.057f,.235f,.176f,.045f);
                tube(.046f,.050f,.235f,.213f,.050f);
                tube(.13f,top-.24f,.098f,.098f,.045f);
                tube(top-.24f,top-.055f,.098f,.248f,.045f);
                tube(top-.055f,top,.248f,.248f,.045f);
                for(float y=.32f;y<top-.32f;y+=1.65f) {
                    tube(y,y+.035f,.098f,.098f,.052f);
                    box(Trim,x-.032f,x+.032f,y,.035f,skin,.06f);
                }
                break;
            }
        }
    }
    for(const auto& opening:w.at(3)) {
        const float l=opening.at(0),r=opening.at(1),y=opening.at(2),top=opening.at(3);
        const bool door=opening.at(4);
        const auto roof=[&](float x){return std::lerp(a[1],b[1],x/length);};
        if(!(l>.06f&&r<length-.06f&&r-l>.55f&&top-y>.48f&&y>=-.025f&&
             top+.16f<std::min(roof(l),roof(r))))continue;
        const float h=top-y,border=.074f;
        box(Trim,l,l+border,y,h,skin,.113f);
        box(Trim,r-border,r,y,h,skin,.113f);
        box(Trim,l+border,r-border,top-border,border,skin,.113f);
        box(Trim,l-.05f,r+.05f,y-.025f,.08f,skin,door?.21f:.164f);
        // Glass sits behind the reveal. No inferred line of sight through a
        // wall: the opaque backing is retained for an unknown interior.
        const float glassBase=y+(door?.61f*h:.055f);
        if(extended&&door&&r-l<1.8f&&h>1.45f) {
            fit(entranceStyle,l+.04f,r-.04f,y+.01f,h-.02f,.159f,.052f);
            // Inferred entrance kit. Reserve the threshold and a clear
            // bay on either side. Never project through a neighbouring cut.
            float left=l-.10f,right=length-r-.10f;
            for(const auto& other:w.at(3)) {
                if(&other==&opening)continue;
                float a0=other.at(0),a1=other.at(1);
                if(a1<=l)left=std::min(left,l-a1-.1f);
                else if(a0>=r)right=std::min(right,a0-r-.1f);
                else left=right=0;
            }
            if(home&&y<.62f&&std::min(left,right)>.22f&&std::min(roof(l-.22f),roof(r+.22f))>top+.47f) {
                float reach=lining=="plaster"?.61f:.86f;
                box(Roof,l-.22f,r+.22f,top+.19f,.085f,skin,reach);
                box(Trim,l-.22f,r+.22f,top+.146f,.056f,reach-.04f,reach+.018f);
                for(float x:{l-.15f,r+.15f}) {
                    box(Trim,x-.046f,x+.046f,top+.069f,.119f,skin,reach-.041f);
                    if(reach>.8f)box(Door,x-.04f,x+.04f,0,top+.069f,reach-.18f,reach-.10f);
                }
                if(y>.14f) {
                    int steps=int(std::ceil(y/.18f));
                    for(int k=1;k<steps;++k)
                        box(Roof,l-.105f,r+.105f,0,y*k/steps,skin,.40f+.27f*(steps-k));
                }
                if(std::max(left,right)>1.22f) {
                    // Timber planter beside the landing, with a recessed fill.
                    float x=right>=left?r+.29f:l-1.13f;
                    box(Door,x,x+.84f,.015f,.36f,.125f,.50f);
                    for(int j=0;j<3;++j)box(Roof,x,x+.84f,.026f+j*.115f,.098f,.50f,.525f);
                    for(float z:{.11f,.49f})box(Trim,x-.02f,x+.86f,.37f,.044f,z,z+.05f);
                    for(float side:{x-.02f,x+.81f})box(Trim,side,side+.05f,.37f,.044f,.16f,.49f);
                }
            }
        } else if(fittings&&!door) {
            // Fit the joinery over the original reveal, in front of the pane.
            // Neither the opening nor the opaque survey backing moves.
            const float width=r-l-.097f,height=top-glassBase-.055f;
            fit(width>1.38f*height?1u:0u,l+.0485f,r-.0485f,glassBase-.009f,height,.076f,.048f);
        }
        // Sample the inset of the original pane, including blinds and the
        // coloured sky ramp. Avoid bleeding the painted border onto the glass.
        const auto tex=[&](float x,float y)->UV{return {std::lerp(u,v,x/length),base+scale*y};};
        const float left=l+.128f,right=r-.128f,low=glassBase+.069f,high=top-.127f;
        quad(pages[Pane],{at(l+border,glassBase,.046f),at(r-border,glassBase,.046f),
                          at(r-border,top-border,.046f),at(l+border,top-border,.046f)},
            {tex(left,low),tex(right,low),tex(right,high),tex(left,high)});
        auto& verts=pages[Pane].vertices;
        // Retain the original UV and pane corner in the low bands. The
        // upper bands carry one stable furnishing key per inferred opening.
        // Splitting it over both axes limits UV rounding on large atlases.
        const uint32_t key=(room++*37u)&63u;
        for(size_t i=verts.size()-4;i<verts.size();++i) {
            verts[i].uv[0]+=4.f*float(key&7u);
            verts[i].uv[1]+=4.f*float(key>>3);
        }
        verts[verts.size()-3].uv[0]+=2.f;
        verts[verts.size()-2].uv[0]+=2.f;
        verts[verts.size()-2].uv[1]+=2.f;
        verts[verts.size()-1].uv[1]+=2.f;
        // Frame gasket, rain hood and a projecting sill. All pieces use
        // the original object ID and the same per-camera residency gate.
        box(Trim,l-.035f,r+.035f,top,.027f,skin,.145f);
        const float innerTop=top-border;
        box(Trim,l+border,l+border+.022f,glassBase,innerTop-glassBase,.046f,.078f);
        box(Trim,r-border-.022f,r-border,glassBase,innerTop-glassBase,.046f,.078f);
        if(!door) {
            box(Trim,l-.051f,r+.051f,y-.058f,.034f,.134f,.165f);
            if(h>1.12f&&r-l>.95f)box(Trim,l+border,r-border,top-.345f,.039f,.046f,.086f);
        }
        if(door) {
            box(Door,l+border,r-border,y+.055f,glassBase-y-.055f,skin,.067f);
            box(Trim,l+border,r-border,glassBase-.041f,.042f,.067f,.102f);
            const float handle=y+std::min(.86f,.45f*h);
            box(Trim,r-.25f,r-.13f,handle,.035f,.067f,.134f);
            if(glassBase-y>.6f) {
                box(Door,l+.135f,r-.135f,y+.125f,glassBase-y-.22f,.067f,.083f);
                box(Trim,l+.06f,r-.06f,y-.10f,.076f,skin,.37f);
            }
        } else if(r-l>1.22f) {
            const auto mid=.5f*(l+r);
            box(Trim,mid-.023f,mid+.023f,glassBase,top-border-glassBase,.046f,.09f);
        }
    }
}
}

FacadeRelief::FacadeRelief(const std::filesystem::path& path,const NativeVoxelScene& seed,
                           const std::function<Texture(const std::filesystem::path&,NativeTextureEncoding)>& decode) {
    const auto doc=Json::parse(std::ifstream(path));
    if(doc.at("format")!="inferred-facade-v1"||doc.at("anchor").get<std::array<double,4>>()!=seed.anchor||
       !doc.at("shells").is_array()||doc.at("shells").size()>4096)
        throw std::invalid_argument("invalid facade recipe or chart");
    std::unordered_map<std::string_view,uint32_t> parents;
    for(const auto& d:seed.draws)if(!d.terrain&&!d.transparent)parents.try_emplace(d.object,d.geometry);
    size_t bytes=0;
    if(doc.contains("wall_pbr")) {
        const auto& maps=doc.at("wall_pbr");
        normal_=decode(path.parent_path()/maps.at("normal").get<std::string>(),NativeTextureEncoding::Linear);
        orm_=decode(path.parent_path()/maps.at("orm").get<std::string>(),NativeTextureEncoding::Linear);
        if(normal_->width!=orm_->width||normal_->height!=orm_->height)
            throw std::invalid_argument("inconsistent facade detail charts");
        bytes=normal_->rgba.size()+orm_->rgba.size();
    }
    if(doc.contains("window_kit")) {
        const auto& kit=doc.at("window_kit");
        for(unsigned i=0;i<2;++i)modules_[i]=modulePage(kit.at("frames").at(i));
        const auto charts=[&](const Json& maps,auto& out) {
            constexpr std::array keys{"color","normal","orm"};
            size_t total=0;
            for(unsigned i=0;i<3;++i) {
                const auto file=path.parent_path()/maps.at(keys[i]).get<std::string>();
                out[i]=decode(file,i?NativeTextureEncoding::Linear:NativeTextureEncoding::Srgb);
                if(out[i]->width!=out[0]->width||out[i]->height!=out[0]->height)
                    throw std::invalid_argument("inconsistent facade charts");
                total+=out[i]->rgba.size();
                if(total>(48ull<<20))throw std::invalid_argument("excessive facade atlas");
            }
        };
        charts(kit.at("maps"),windowMaps_);
        if(kit.contains("fittings")&&!kit.at("fittings").empty()) {
            const auto& parts=kit.at("fittings");
            modules_[2]=modulePage(parts.at("door"));
            modules_[3]=modulePage(parts.at("cornice"));
            modules_[4]=modulePage(parts.at("base"));
            if(parts.contains("alternates")) {
                const auto& doors=parts.at("alternates");
                if(!doors.is_array()||doors.size()!=2)throw std::invalid_argument("invalid entrance styles");
                modules_[5]=modulePage(doors.at(0));
                modules_[6]=modulePage(doors.at(1));
            }
            charts(parts.at("maps"),trimMaps_);
        }
    }
    for(const auto& item:doc.at("shells")) {
        const auto name=item.at("id").get<std::string>();
        const auto it=parents.find(name);
        if(it==parents.end())continue;
        Shell shell{};
        shell.parent=seed.geometry.at(it->second);
        shell.origin=item.at("position").get<Point>();
        shell.roofTint={.28f,.29f,.31f};
        shell.wallTint=item.value("wall_tint",shell.wallTint);
        for(float v:shell.wallTint)if(!(v>=0&&v<=1))throw std::invalid_argument("invalid wall tint");
        const auto& walls=item.at("walls");
        if(!walls.is_array()||walls.empty()||walls.size()>512)throw std::invalid_argument("invalid facade wall count");
        Pages pages;
        uint32_t room=2166136261u;
        for(unsigned char c:name)room=(room^c)*16777619u;
        const auto lining=item.value("cladding",std::string{});
        unsigned door=modules_[5]&&!lining.empty()?std::array<unsigned,3>{2,5,6}[room%3]:2;
        for(const auto& w:walls)buildWall(pages,w,room,modules_[0]?&shell.fittings:nullptr,
                                         bool(modules_[2]),lining,door);
        if(item.contains("roof_caps"))buildRoofCaps(pages[Trim],item.at("roof_caps"));
        if(item.contains("roof_folds")) {
            shell.roofTint=item.at("roof_tint").get<Point>();
            for(float c:shell.roofTint)if(!(c>=0&&c<=1))throw std::invalid_argument("invalid roof tint");
            const auto& folds=item.at("roof_folds");
            if(!folds.is_array()||folds.size()>4096)throw std::invalid_argument("invalid roof folds");
            for(const auto& segment:folds) {
                const auto a=segment.at(0).get<Point>(),b=segment.at(1).get<Point>();
                const float dx=b[0]-a[0],dz=b[2]-a[2],span=std::hypot(dx,dz);
                if(!(span>.02f&&span<750&&std::abs(b[1]-a[1])<250))
                    throw std::invalid_argument("invalid panel joint");
                // Two inclined flanges. Keep the original roof visible between them.
                const auto at=[&](Point p,float side) {
                    return Point{p[0]+side*dz/span,p[1]+(side==0?.031f:.004f),p[2]-side*dx/span};
                };
                for(float lo:{-.018f,0.f}) {
                    const float hi=lo+.018f;
                    quad(pages[Roof],{at(a,lo),at(b,lo),at(b,hi),at(a,hi)});
                }
            }
        }
        shell.atlas=decode(path.parent_path()/item.at("atlas").get<std::string>(),NativeTextureEncoding::Srgb);
        bytes+=shell.atlas->rgba.size();
        for(size_t i=0;i<pages.size();++i)if(!pages[i].vertices.empty()) {
            auto& g=pages[i];
            bytes+=g.vertices.size()*sizeof(NativeSurfaceVertex)+g.indices.size()*sizeof(uint32_t);
            g.sphere=nativePageSphere(g);
            validateNativeGeometryPage(g);
            shell.pages[i]=std::make_shared<const NativeGeometryPage>(std::move(g));
        }
        bytes+=shell.fittings.size()*sizeof(FacadeFitting);
        if(bytes>(128ull<<20)||!shells_.try_emplace(name,std::move(shell)).second)
            throw std::invalid_argument("excessive or duplicate facade relief");
    }
}

void FacadeRelief::append(NativeVoxelScene& scene,const NativeVoxelView& view)const {
    constexpr std::array<std::array<float,4>,4> tint{{{1,1,1,1},{.62f,.61f,.56f,1},
        {1,1,1,1},{.163f,.185f,.155f,1}}};
    constexpr std::array<float,5> roughness{.82f,.52f,.29f,.59f,.57f};
    uint32_t pbr=UINT32_MAX,frames=UINT32_MAX,trims=UINT32_MAX;
    std::array<uint32_t,7> styles;
    styles.fill(UINT32_MAX);
    std::unordered_set<std::string_view> seen;
    const auto count=scene.draws.size();
    for(size_t i=0;i<count;++i) {
        const auto found=shells_.find(scene.draws[i].object);
        if(found==shells_.end())continue;
        const auto& [id,s]=*found;
        if(s.parent.lock()!=scene.geometry.at(scene.draws[i].geometry))continue;
        const auto pose=scene.draws[i].pose;
        const auto& bounds=s.pages[Wall]->sphere;
        const float distance=std::hypot(view.eye[0]-pose[12],view.eye[1]-pose[13],view.eye[2]-pose[14])-bounds[3];
        if(distance>160.f||std::hypot(pose[12]-s.origin[0],pose[13]-s.origin[1],pose[14]-s.origin[2])>.025f)continue;
        if(!seen.insert(id).second)continue;
        if(distance<42.f) {
            // Use only surviving parent pages. Windows and trim must not
            // contribute the same facade solid angle again.
            const auto& verts=s.pages[Wall]->vertices;
            for(size_t k=0;k+3<verts.size();k+=4) {
                const auto world=[&](unsigned j) {
                    auto v=verts[k+j].position;
                    Point q{};
                    for(unsigned m=0;m<3;m++)q[m]=pose[12+m]+pose[m]*v[0]+pose[m+4]*v[1]+pose[m+8]*v[2];
                    return q;
                };
                const auto a=world(0),b=world(1),c=world(2),d=world(3);
                float x=b[0]-a[0],z=b[2]-a[2],len=std::hypot(x,z);
                if(len<.01f)continue;
                float halfHeight=.25f*(c[1]+d[1]-a[1]-b[1]);
                const auto& tint=s.wallTint;
                scene.radiancePatches.push_back({{.5f*(a[0]+b[0]),a[1]+halfHeight,.5f*(a[2]+b[2]),len*.5f},
                    {-z/len,0,x/len,halfHeight},{tint[0],tint[1],tint[2],.9f}});
            }
        }
        const auto texture=uint32_t(scene.textures.size());
        scene.textures.push_back(s.atlas);
        for(unsigned j=0;j<s.pages.size();++j)if(s.pages[j]) {
            NativeSurfaceDraw draw;
            draw.detail=NativeSurfaceDraw::Detail::FacadeRelief;
            // Profile 1 = cladding, 2 = trim, 3 = glass, 4 = door, 5 = standing seam.
            draw.groundMaterialDetail=j+1;
            draw.object=id;draw.pose=pose;
            draw.geometry=uint32_t(scene.geometry.size());
            scene.geometry.push_back(s.pages[j]);
            if(j==Wall||j==Pane)draw.texture=texture;
            if(j==Roof)draw.tint={s.roofTint[0],s.roofTint[1],s.roofTint[2],1};
            else draw.tint=tint[j];
            draw.surface={1,roughness[j],0,0};
            if(j==Wall&&normal_) {
                if(pbr==UINT32_MAX) {
                    pbr=uint32_t(scene.textures.size());
                    scene.textures.push_back(normal_);
                    scene.textures.push_back(orm_);
                }
                draw.normalTexture=pbr;
                draw.surfaceTexture=pbr+1;
                draw.surface[1]=.96f;
            }
            scene.draws.push_back(std::move(draw));
        }
        for(const auto& [opening,style]:s.fittings) {
            auto placement=multiplyNativeMatrices(pose,opening);
            const float range=std::hypot(placement[12]-view.eye[0],placement[13]-view.eye[1],placement[14]-view.eye[2]);
            if(range>65.f)continue;
            const bool trim=style==3||style==4;
            auto& chart=trim?trims:frames;
            if(styles[style]==UINT32_MAX) {
                styles[style]=uint32_t(scene.geometry.size());
                scene.geometry.push_back(modules_[style]);
            }
            if(chart==UINT32_MAX) {
                const auto& maps=trim?trimMaps_:windowMaps_;
                chart=uint32_t(scene.textures.size());
                scene.textures.insert(scene.textures.end(),maps.begin(),maps.end());
            }
            // Collapse subpixel relief behind the reveal as it recedes.
            const float scale=std::clamp((65.f-range)/18.f,0.f,1.f);
            placement[12]-=(1.f-scale)*placement[8]*1.4f;
            placement[13]-=(1.f-scale)*placement[9]*1.4f;
            placement[14]-=(1.f-scale)*placement[10]*1.4f;
            auto& draw=scene.draws.emplace_back();
            draw.object=id;draw.pose=placement;draw.geometry=styles[style];
            draw.detail=NativeSurfaceDraw::Detail::FacadeRelief;
            draw.groundMaterialDetail=style<2?6u:trim?style+5u:7u;
            draw.texture=chart;draw.normalTexture=chart+1;draw.surfaceTexture=chart+2;
            draw.surface={1,1,1,0};
        }
    }
    // Older archives may carry a separate trim mesh. Suppress it only
    // where this frame has a confirmed replacement on the matching host.
    if(!seen.empty())std::erase_if(scene.draws,[&](const NativeSurfaceDraw& d) {
        const std::string_view name=d.object;
        return name.ends_with("-trim")&&seen.contains(name.substr(0,name.size()-5));
    });
}
}
