#include "ProductViewport.h"
#include "viewport3d/CockpitHud.h"
#include "base/PlatformPresentation.h"
#include <numbers>
#include <glm/gtc/matrix_transform.hpp>
namespace vsgraysim::viewport3d {
namespace {
using json=nlohmann::json;
constexpr const char* cockpitEffectOwner="cockpit-ownship";
double value(const json& j,const char* name,double fallback=0){const auto i=j.find(name);return i!=j.end()&&i->is_number()&&std::isfinite(i->get<double>())?i->get<double>():fallback;}
double groundSpeed(const json& s){return std::hypot(s["velocity"][0].get<double>(),s["velocity"][2].get<double>());}
std::string sceneObject(const json& s) {
    const auto object=s.find("scene_object");
    return object!=s.end()&&object->is_string()?object->get<std::string>():std::string{};
}
using Vector=render::NativeEarthVector;
constexpr double degreesToRadians=std::numbers::pi/180.;
Vector rotateCockpit(const Vector& p,double yaw,double pitch,double roll=0.) {
    const auto y=yaw*degreesToRadians,t=pitch*degreesToRadians,r=roll*degreesToRadians;
    const double x=p[0]*std::cos(r)+p[1]*std::sin(r);
    const double up=-p[0]*std::sin(r)+p[1]*std::cos(r);
    const double south=up*std::sin(t)+p[2]*std::cos(t);
    return {x*std::cos(y)-south*std::sin(y),up*std::cos(t)-p[2]*std::sin(t),x*std::sin(y)+south*std::cos(y)};
}
Vector offset(Vector position,const Vector& displacement,double scale=1.) {
    for(size_t i=0;i<position.size();++i)position[i]+=displacement[i]*scale;
    return position;
}
Vector earthDirection(const render::NativeEarthChart& chart,const Vector& v) {
    Vector ecef{};
    for(size_t i=0;i<ecef.size();++i)ecef[i]=chart.east[i]*v[0]+chart.up[i]*v[1]+chart.south[i]*v[2];
    return ecef;
}
Vector bodyDirection(const json& state,const Vector& p) {
    return rotateCockpit(p,value(state,"yaw"),value(state,"pitch"),value(state,"roll"));
}
render::NativeMatrix nativeMatrix(const glm::dmat4& matrix) {
    render::NativeMatrix pose{};
    for(int c=0;c<4;++c)for(int r=0;r<4;++r)pose[size_t(c*4+r)]=float(matrix[c][r]);
    return pose;
}

glm::dmat4 stickMatrix(const platform_animation::CabinPose& pose){
    const auto base=glm::translate(glm::dmat4(1.),glm::dvec3(.59,-.56,-.33));
    return glm::rotate(glm::rotate(base,pose.stickRoll,{0,0,-1}),pose.stickPitch,{1,0,0});
}
glm::dmat4 throttleMatrix(const platform_animation::CabinPose& pose){
    return glm::translate(glm::dmat4(1.),glm::dvec3(-.60,-.55,-.33+pose.throttleOffset));
}
glm::dmat4 switchMatrix(size_t index,double angle){
    const auto base=glm::translate(glm::dmat4(1.),glm::dvec3(fighterCabinControls()[index].center));
    return glm::rotate(base,angle,index==6?glm::dvec3(0,0,1):glm::dvec3(1,0,0));
}
const auto& photoQuad() {
    static const auto page=[] {
        auto quad=std::make_shared<render::NativeGeometryPage>();
        quad->vertices={{{-.5f,.5f,0},{0,0,1},{0,0}},{{-.5f,-.5f,0},{0,0,1},{0,1}},
            {{.5f,-.5f,0},{0,0,1},{1,1}},{{.5f,.5f,0},{0,0,1},{1,0}}};
        quad->indices={0,1,2,0,2,3};
        quad->sphere=render::nativePageSphere(*quad);
        return quad;
    }();
    return page;
}
}
bool AircraftCockpitFeature::validTelemetry(const json& s) {
    if(!s.is_object())return false;
    for(const auto* k:{"yaw","pitch","roll","speed","sim_time"})if(!s.contains(k)||!s[k].is_number()||!std::isfinite(s[k].get<double>()))return false;
    for(const auto* k:{"position","velocity"}){if(!s.contains(k)||!s[k].is_array()||s[k].size()!=3)return false;for(const auto& v:s[k])if(!v.is_number()||!std::isfinite(v.get<double>()))return false;}
    return true;
}

void AircraftCockpitFeature::configure(const Json& j){
    if(!j.is_object())return;
    ViewFeature::configure(j);
    const auto mode=j.value("view_mode",mode_);
    if(mode!="pilot"&&mode!="overview"&&mode!="external")throw std::invalid_argument("invalid cockpit camera mode");
    const double yaw=j.value("look_yaw_deg",lookYaw_),pitch=j.value("look_pitch_deg",lookPitch_),fov=j.value("fov_deg",fov_);
    const bool hud=j.value("hud",hudEnabled_);
    chaseDistance_=std::clamp(j.value("chase_distance",chaseDistance_),10.,1000.);
    const auto modelId=j.value("model_id",animationId_);
    if(modelId!=animationId_) {

        cabinModel_=platform_animation::findCockpitModel(modelId);
        animationId_=modelId;
    }
    const auto category=j.value("cockpit_category",cockpitCategory_);
    if(category!=cockpitCategory_) {
        cockpitCategory_=category;
        interior_=cockpitInterior(category);
        nativeCabin_={};
        nativeFighterCabin_={};
        ++nativeRevision_;

    }
    if(j.contains("photo_panel")) {
        if(photoPanel_.configure(j.at("photo_panel"))) {
            pages_={};hover_=CabinAction::None;lightStep_=1;
            nativeInteriorVisible_=nativePhotoActive_=nativeSpatialActive_=false;

            ++nativeRevision_;
        }
    }
    if(mode!=mode_||lookYaw_!=yaw||lookPitch_!=pitch||fov_!=fov||hudEnabled_!=hud) {
        hover_=CabinAction::None;
        ++nativeRevision_;
    }
    mode_=mode;lookYaw_=yaw;lookPitch_=pitch;fov_=fov;hudEnabled_=hud;
}
void AircraftCockpitFeature::setAircraft(const json& j,bool fresh) {
    const bool valid=validTelemetry(j);
    const bool changed=valid?j!=aircraft_:!aircraft_.empty();
    if(changed||fresh_!=fresh)++nativeRevision_;
    if(changed)aircraft_=valid?j:json::object();
    fresh_=fresh;
}

void AircraftCockpitFeature::synchronizeCamera(ViewportContext& ctx){
    earth::NativeEarthCamera camera;
    if(!readNativeCamera(camera))return;
    const auto vec=[](const Vector& p){return glm::dvec3(p[0],p[1],p[2]);};
    ctx.pose={vec(camera.eye),vec(camera.target),vec(camera.up)};
}
bool AircraftCockpitFeature::readNativeCamera(earth::NativeEarthCamera& camera) const {
    if(!enabled()||mode_=="overview"||!owner||!validTelemetry(aircraft_))return false;
    const auto* anchor=&owner->context().anchor;
    if(!anchor)return false;
    const auto chart=render::nativeEarthChart({anchor->lat_deg,anchor->lon_deg,anchor->alt_m,anchor->heading_deg});
    const auto centre=aircraft_.at("position").get<Vector>();
    if(mode_=="pilot") {
        const auto eye=offset(centre,bodyDirection(aircraft_,{interior_.eye.x,interior_.eye.y,interior_.eye.z}));
        const auto forward=bodyDirection(aircraft_,rotateCockpit({0,0,-1},lookYaw_,lookPitch_));
        camera.eye=chart.toEcef(eye);
        camera.target=chart.toEcef(offset(eye,forward,1000.));
        camera.up=earthDirection(chart,bodyDirection(aircraft_,rotateCockpit({0,1,0},lookYaw_,lookPitch_)));
    } else {
        const double elevation=std::clamp(15.+lookPitch_,-60.,75.)*degreesToRadians;
        const auto orbit=rotateCockpit({0,std::sin(elevation)*chaseDistance_,std::cos(elevation)*chaseDistance_},
            value(aircraft_,"yaw")+lookYaw_,0.);
        camera.eye=chart.toEcef(offset(centre,orbit));
        camera.target=chart.toEcef(centre);
        camera.up=chart.up;
    }
    camera.verticalFovRadians=float(fov_*degreesToRadians);
    camera.nearM=.04;
    camera.farM=5.e7;
    return true;
}

void AircraftCockpitFeature::appendNativePresentation(render::NativeVoxelScene& scene,render::NativeVoxelView& view,
    unsigned width,unsigned height) {
    if(!enabled()||mode_!="pilot"||!validTelemetry(aircraft_)||
       gui::platformDomain(aircraft_)!=gui::PlatformDomain::Air)return;
    const auto object=sceneObject(aircraft_);
    if(!object.empty()) {
        // Apply cockpit visibility to this view's draw list only. Publication,
        // collision and the scene seen by other viewers retain the ownship.
        std::erase_if(scene.draws,[&](const auto& item){return item.object==object;});
        std::erase_if(scene.solids,[&](const auto& item){return item.object==object;});
    }
    appendNativeCabin(scene,view,owner->context().anchor,width,height);
    if(!hudEnabled_)return;
    const FlightHudInput input{value(aircraft_,"yaw"),value(aircraft_,"pitch"),value(aircraft_,"roll"),
        groundSpeed(aircraft_)*1.943844,value(aircraft_,"altitude_m",aircraft_["position"][1].get<double>()),
        lookYaw_,lookPitch_,fov_,interior_.glassHalfWidth,interior_.glassCentreY,interior_.glassHalfHeight,
        interior_.glassDepth,fresh_,aircraft_.contains("altitude_m")};
    appendFlightHud(input,width,height,view.overlayLines);
}
platform_animation::CabinPose AircraftCockpitFeature::cabinPose() const {
    if(!cabinModel_)return {};
    const auto control=aircraft_.find("flight_control");
    const auto fc=control!=aircraft_.end()&&control->is_object()?&*control:nullptr;
    const auto actual=fc?fc->find("actual"):aircraft_.end();
    const auto axis=[&](const char* name,double fallback=0.) {
        return fc&&actual!=fc->end()&&actual->is_object()?value(*actual,name,fallback):fallback;
    };
    const auto systems=fc?fc->value("systems",json::object()):json::object();
    const auto selected=[&](const char* name) {
        const auto field=systems.find(name);
        return field!=systems.end()&&field->is_boolean()&&field->get<bool>();
    };
    const bool hold=fc&&fc->value("mode",std::string{})=="altitude_hold";
    return cabinModel_->pose({axis("throttle",.5),axis("elevator"),axis("aileron"),lightStep_,hudEnabled_,hold,
        selected("gear_down"),selected("nav_lights"),selected("landing_light")});
}

void AircraftCockpitFeature::appendNativeCabin(render::NativeVoxelScene& scene,render::NativeVoxelView& view,
    const simcore::geo::GeoAnchor& anchor,unsigned width,unsigned height) {
    const auto sceneChart=render::nativeEarthChart(scene.anchor);
    const auto aircraftChart=render::nativeEarthChart({anchor.lat_deg,anchor.lon_deg,anchor.alt_m,anchor.heading_deg});
    const auto eye=offset(aircraft_.at("position").get<Vector>(),
        bodyDirection(aircraft_,{interior_.eye.x,interior_.eye.y,interior_.eye.z}));
    const auto ecef=aircraftChart.toEcef(eye);
    const auto origin=sceneChart.toLocal(ecef);
    render::NativeMatrix body{};
    for(size_t c=0;c<3;++c) {
        Vector axis{};
        axis[c]=1.;
        const auto tip=sceneChart.toLocal(offset(ecef,earthDirection(aircraftChart,bodyDirection(aircraft_,axis))));
        for(size_t r=0;r<3;++r)body[4*c+r]=float(tip[r]-origin[r]);
    }
    for(size_t r=0;r<3;++r)body[12+r]=float(origin[r]);
    body[15]=1.f;
    const auto submit=[&](std::string name,const auto& geometry,const auto& texture,const glm::dmat4& mount,
                          bool blended=false,bool illuminated=false,float coverage=1.f,
                          const std::shared_ptr<const render::NativeTexturePage>& finish={},
                          const std::shared_ptr<const render::NativeTexturePage>& glow={}) {
        if(!geometry||!texture)return;
        render::NativeSurfaceDraw draw;
        draw.object=std::move(name);
        draw.geometry=uint32_t(scene.geometry.size());
        draw.texture=uint32_t(scene.textures.size());
        draw.pose=render::multiplyNativeMatrices(body,nativeMatrix(mount));
        draw.transparent=blended;
        draw.tint={1,1,1,coverage};
        draw.surface={1,.8f,0,0};
        if(illuminated) {
            draw.emissiveTexture=draw.texture;
            draw.tint={0,0,0,coverage};
        }
        scene.geometry.push_back(geometry);
        scene.textures.push_back(texture);
        if(finish) {
            draw.surface={1,1,1,0};
            draw.surfaceTexture=uint32_t(scene.textures.size());
            scene.textures.push_back(finish);
        }
        if(glow) {
            draw.emissiveTexture=uint32_t(scene.textures.size());
            scene.textures.push_back(glow);
        }
        scene.draws.push_back(std::move(draw));
    };
    const auto artwork=photoPanel_.nativeArtwork();
    const bool spatial=artwork&&photoPanel_.spatialRequested()&&interior_.interior;
    nativePhotoActive_=nativeSpatialActive_=nativeInteriorVisible_=false;
    const glm::dmat4 identity(1);
    constexpr std::array<float,3> lamps{0.f,.26f,1.f};
    const float daylight=std::clamp((view.sunDirection[1]+.08f)*5.f,0.f,1.f);
    const auto instruments=[&] {
        return photoPanel_.nativeInstruments(aircraft_,fresh_,lamps[lightStep_],daylight,pages_);
    };
    if(spatial) {
        if(!nativeFighterCabin_.panel)nativeFighterCabin_=makeNativeFighterCabin(interior_);
        const auto& cabin=nativeFighterCabin_;
        const auto part=[&](std::string name,const NativeCabinInterior& item,const glm::dmat4& mount,bool blended=false) {
            submit(std::move(name),item.geometry,item.palette,mount,blended,false,1.f,item.finish);
        };
        part("@cockpit-interior",cabin.hull,identity);
        submit("@cockpit-photo",cabin.panel,artwork,identity,false,false,1.f,{},
            photoPanel_.nativeLegendLight(lightStep_,lamps[lightStep_]));
        submit("@cockpit-instruments",cabin.instruments,instruments(),identity,true,true);
        part("@cockpit-combiner",cabin.pane,identity,true);
        const auto pose=cabinPose();
        part("@cockpit-stick",cabin.stick,stickMatrix(pose));
        part("@cockpit-throttle",cabin.throttle,throttleMatrix(pose));
        const std::array angles{pose.lamp,pose.hud,pose.hold,pose.gear,pose.navLight,pose.landingLight};
        for(size_t i=0;i<cabin.switches.size();++i) {
            part("@cockpit-switch-"+std::to_string(i),cabin.switches[i],switchMatrix(i+6,angles[i]));
        }
        nativePhotoActive_=nativeSpatialActive_=nativeInteriorVisible_=true;
        if(hover_!=CabinAction::None&&width&&height)for(const auto& control:fighterCabinControls()) {
            if(control.action!=hover_)continue;
            const auto head=glm::inverse(glm::mat4_cast(simcore::bodyHeading(lookYaw_,lookPitch_,0.)));
            const auto p=glm::dmat3(head)*glm::dvec3(control.center);
            if(p.z>=-.04)break;
            const double focal=height*.5/std::tan(fov_*degreesToRadians*.5);
            const float x=float(width*.5-p.x/p.z*focal),y=float(height*.5+p.y/p.z*focal);
            if(x<0||y<0||x>=width||y>=height)break;
            constexpr int steps=20;
            constexpr float radius=10.f;
            for(int i=0;i<steps;++i) {
                const auto point=[&](int j) {
                    const double angle=2*std::numbers::pi*j/steps;
                    return std::array{float(x+radius*std::cos(angle)),float(y+radius*std::sin(angle)),0.f};
                };
                view.overlayLines.push_back({point(i),point(i+1),{.62f,.83f,.46f,.82f},1.25f,
                    render::NativeVoxelOverlaySpace::Pixels});
            }
            break;
        }
    } else if(artwork) {
        // A non-spatial profile retains its feathered, head-dependent photo
        // panel. Its live instruments and grip sprites share the same mount.
        const double opacity=std::clamp((63.-std::abs(lookYaw_))/30.,0.,1.);
        if(width<250||height<160||opacity<=0.)return;
        const double aspect=double(artwork->width)/artwork->height;
        const double w=std::min(width*.97,height*.72*aspect),h=w/aspect;
        const double x=width*.5-std::sin(lookYaw_*degreesToRadians)*w*.51;
        const double top=height-h*.75+lookPitch_*height*.009;
        if(top>=height)return;
        const double focal=height*.5/std::tan(fov_*degreesToRadians*.5);
        const auto head=glm::mat4_cast(simcore::bodyHeading(lookYaw_,lookPitch_,0.));
        const auto mount=[&](double depth) {
            const auto projection=depth/focal;
            return glm::scale(glm::translate(head,glm::dvec3((x-width*.5)*projection,(height*.5-top-h*.5)*projection,-depth)),glm::dvec3(w*projection,h*projection,1.));
        };
        submit("@cockpit-photo",photoQuad(),artwork,mount(.60),true,true,float(opacity));
        submit("@cockpit-instruments",photoQuad(),instruments(),mount(.59),true,true,float(opacity));
        nativePhotoActive_=true;
    } else if(interior_.interior) {
        if(!nativeCabin_.geometry)nativeCabin_=makeNativeCockpitInterior(interior_);
        submit("@cockpit-interior",nativeCabin_.geometry,nativeCabin_.palette,identity);
        nativeInteriorVisible_=bool(nativeCabin_.geometry);
    }
}

CabinAction AircraftCockpitFeature::cabinPick(double x,double y,double width,double height) const {
    if(!nativeSpatialActive_||width<=0||height<=0||x<0||y<0||x>=width||y>=height)return CabinAction::None;
    const double focal=height*.5/std::tan(glm::radians(fov_*.5));
    const auto view=glm::mat4_cast(simcore::bodyHeading(lookYaw_,lookPitch_,0.));
    const auto ray=glm::dmat3(view)*glm::dvec3((x-width*.5)/focal,(height*.5-y)/focal,-1);
    const auto direction=glm::vec3(glm::normalize(ray));
    return pickFighterCabin(direction,nativeFighterCabin_.occluders);
}
void AircraftCockpitFeature::selectCabinPage(CabinAction action) {
    const auto previous=pages_;
    switch(action) {
    case CabinAction::LeftFlight:pages_[0]="FLT";break;
    case CabinAction::LeftControl:pages_[0]="CTRL";break;
    case CabinAction::LeftEngine:pages_[0]="ENG";break;
    case CabinAction::RightFlight:pages_[1]="FLT";break;
    case CabinAction::RightControl:pages_[1]="CTRL";break;
    case CabinAction::RightEngine:pages_[1]="ENG";break;
    default:break;
    }
    if(previous!=pages_)++nativeRevision_;
}
void AircraftCockpitFeature::cycleCabinLight(){lightStep_=(lightStep_+1)%3;++nativeRevision_;}

}
