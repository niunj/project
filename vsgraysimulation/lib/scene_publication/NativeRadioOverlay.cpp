#include "NativeRadioOverlay.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace vsgraysim::earth {
using Json=nlohmann::json;
const Json* radioPresentation(const VoxelSceneSnapshot& state) {
    const auto& display=state.scenePresentation;
    auto it=display.find("radio_validation");
    if(it==display.end()||!it->is_object()||it->value("version",0)!=1||
       it->value("tick","")!=std::to_string(state.tick)||
       it->value("state_revision","")!=std::to_string(state.revision)||
       it->value("content_revision","")!=std::to_string(state.contentRevision))return nullptr;
    return &*it;
}

void appendRadioOverlay(const VoxelSceneSnapshot& state,std::vector<render::NativeVoxelOverlayLine>& lines) {
    const auto* packet=radioPresentation(state);
    if(!packet||!packet->contains("overlay"))return;
    using Vec=glm::dvec3;
    using Color=std::array<float,4>;
    const auto point=[](const Json& row) {
        const auto v=row.get<std::array<double,3>>();
        return Vec{v[0],v[1],v[2]};
    };
    const auto line=[&](const Vec& a,const Vec& b,Color color,float width) {
        if(lines.size()>=render::maxNativeVoxelOverlayLines-512||a==b)return;
        lines.push_back({{float(a.x),float(a.y),float(a.z)},{float(b.x),float(b.y),float(b.z)},color,width});
    };
    const auto source=point(packet->at("from_m"));
    auto aim=point(packet->at("to_m"));
    std::optional<double> sea;
    for(const auto& segment:packet->at("overlay"))if(segment.at("kind")=="sea_reflection_incident") {
        aim=point(segment.at("to"));
        sea=aim.y;
        break;
    }
    const double range=glm::length(aim-source);
    const double marker=std::clamp(range*.008,8.,40.);
    for(const auto& segment:packet->at("overlay")) {
        const auto kind=segment.at("kind").get<std::string>();
        const auto a=point(segment.at("from")),b=point(segment.at("to"));
        if(kind=="marker"||kind=="crest"||kind=="sea_reflection_point") {
            const double r=kind=="crest"?marker*.77:marker;
            const Color color=kind=="crest"?Color{1,.65f,.32f,1}:Color{1,.39f,.056f,1};
            line(a-Vec(r,0,0),a+Vec(r,0,0),color,3);
            line(a,a+Vec(0,r*1.7,0),color,3);
            line(a-Vec(0,0,r),a+Vec(0,0,r),color,3);
            continue;
        }
        const bool medium=kind=="p840_liquid"||kind=="p838_rain";
        if(medium||kind=="reference"||kind=="air_ground_reference"||kind=="sea_direct_reference"||
            kind=="sea_reflection_outgoing") {
            const auto length=glm::length(b-a);
            if(!(length>0))continue;
            const auto axis=(b-a)/length;
            const double period=std::max(1.,medium?range/24.:length/28.);
            const double start=medium?glm::length(a-source):0.;
            const double phase=kind=="p838_rain"?period*.5:0.;
            const auto color=medium?(kind=="p840_liquid"?Color{.105f,.496f,1,1}:Color{.80f,.31f,.96f,1}):
                (kind=="sea_reflection_outgoing"?Color{.89f,.42f,.14f,1}:Color{.51f,.62f,.74f,1});
            for(double d=phase-std::fmod(start,period);d<length&&lines.size()<render::maxNativeVoxelOverlayLines-512;d+=period) {
                const auto lo=std::max(0.,d),hi=std::min(length,d+period*(medium?.45:.55));
                if(hi>lo)line(a+axis*lo,a+axis*hi,color,medium?4:3);
            }
        } else if(kind=="p676_gas")line(a,b,{.42f,.78f,.69f,1},1);
        else if(kind=="terrestrial_horizon")line(a,b,{.72f,.29f,.96f,1},3);
        else line(a,b,{.13f,.74f,.59f,1},3);
    }

    // Show the half-power envelope, clipped in scene metres by the same
    // terrain query and reference plane as the validation path.
    const double width=packet->value("beam_hpbw_deg",0.);
    if(!(range>0.&&width>0.&&width<180.))return;
    const auto f=(aim-source)/range;
    const auto right=glm::normalize(glm::cross(f,std::abs(f.y)>.99?Vec(1,0,0):Vec(0,1,0)));
    const auto up=glm::cross(right,f);
    const auto slope=std::tan(glm::radians(width*.5));
    const auto exponent=std::log(.5)/std::log(std::cos(glm::radians(width*.5)));
    const bool terrain=std::any_of(state.objects.begin(),state.objects.end(),[](const auto& obj){return obj.second.role=="terrain";});
    constexpr int sectors=48;
    std::array<Vec,sectors> previous{};
    for(int ring=0;ring<=6;++ring) {
        std::array<Vec,sectors> current{};
        const double radius=slope*ring/6.;
        const double limit=range*std::pow(std::hypot(1.,radius),-exponent);
        for(int i=0;i<(ring?sectors:1);++i) {
            const double angle=2.*std::numbers::pi*i/sectors;
            const auto direction=glm::normalize(f+radius*(right*std::cos(angle)+up*std::sin(angle)));
            double depth=limit;
            if(sea&&direction.y<0.&&source.y>*sea)depth=std::min(depth,(*sea-source.y)/direction.y);
            if(terrain)if(auto hit=raycastVoxelScene(state,source,direction,depth,true))depth=std::min(depth,hit->distance);
            current[i]=source+direction*depth;
            if(ring)line(previous[i],current[i],{.08f,.80f,.62f,.17f},1.5f);
            if(ring==6)line(source,current[i],{.08f,.80f,.62f,.13f},1.3f);
        }
        if(ring)for(int i=0;i<sectors;++i)line(current[i],current[(i+1)%sectors],{.08f,.80f,.62f,.24f},1.f);
        if(!ring)current.fill(current.front());
        previous=current;
    }
}
}
