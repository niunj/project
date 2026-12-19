#include "CockpitPhotoPanel.h"
#include <imgui.h>
#include "CockpitSpatial.h"
#include <QImageReader>
#include <QPainter>
#include <QString>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

namespace vsgraysim::viewport3d {
namespace {
using json=nlohmann::json;
constexpr double radians=.017453292519943295;
QImage loadPhoto(const std::string& path,bool feather) {
    if(path.empty())return {};
    QImageReader reader(QString::fromStdString(path));
    const auto size=reader.size();
    if(!size.isValid()||size.width()>4096||size.height()>4096) {
        spdlog::warn("Cockpit artwork unavailable or exceeds 4096 pixels: {}",path); return {};
    }
    auto image=reader.read().convertToFormat(QImage::Format_RGBA8888);
    if(image.isNull()) {spdlog::warn("Cannot decode cockpit artwork: {}",path); return {};}
    if(feather)for(int y=0;y<image.height();++y) {
        auto* row=image.scanLine(y);
        for(int x=0;x<image.width();++x) {
            const auto smooth=[](double t){t=std::clamp(t,0.,1.);return t*t*(3.-2.*t);};
            row[x*4+3]=uint8_t(row[x*4+3]*smooth(std::min(x,image.width()-1-x)/(image.width()*.026)) *
                smooth(y/(image.height()*.017)));
        }
    }
    return image;
}
std::shared_ptr<const render::NativeTexturePage> nativePhoto(const QImage& image,uint32_t mipLevels=0) {
    if(image.isNull())return {};
    auto page=std::make_shared<render::NativeTexturePage>();
    page->width=uint32_t(image.width());
    page->height=uint32_t(image.height());
    page->maximumMipLevels=mipLevels;
    page->rgba.resize(size_t(page->width)*page->height*4);
    for(uint32_t y=0;y<page->height;++y)
        std::memcpy(page->rgba.data()+size_t(y)*page->width*4,image.constScanLine(int(y)),size_t(page->width)*4);
    return page;
}
std::optional<double> measure(const json& root,const std::string& key) {
    if(key=="ground_speed_kt") {
        const auto x=measure(root,"velocity.0"),z=measure(root,"velocity.2");
        if(x&&z)return std::hypot(*x,*z)*1.943844;
        return {};
    }
    const auto* value=&root;
    for(size_t start=0;start<key.size();) {
        const auto end=key.find('.',start);const auto field=key.substr(start,end-start);
        if(value->is_array()) {
            size_t index=0;const auto last=field.data()+field.size();const auto [ptr,error]=std::from_chars(field.data(),last,index);
            if(error!=std::errc{}||ptr!=last||index>=value->size())return {};
            value=&value->at(index);
        } else if(value->is_object()) {auto i=value->find(field);if(i==value->end())return {};value=&*i;}
        else return {};
        if(end==std::string::npos)break;
        start=end+1;
    }
    if(value->is_number()&&std::isfinite(value->get<double>()))return value->get<double>();
    return {};
}
struct Rect { ImVec2 a,b; float width()const{return b.x-a.x;}float height()const{return b.y-a.y;}
    ImVec2 point(float u,float v)const{return {a.x+u*width(),a.y+v*height()};}
    Rect relative(const json& r)const {const auto q=r.get<std::array<float,4>>();return {point(q[0],q[1]),point(q[0]+q[2],q[1]+q[3])};}
};
std::string valueText(std::optional<double> value,int precision=0) {
    if(!value)return "---";
    char s[48]; std::snprintf(s,sizeof(s),"%.*f",precision,*value);return s;
}
}
CockpitPhotoPanel::CockpitPhotoPanel()=default;
CockpitPhotoPanel::~CockpitPhotoPanel()=default;
bool CockpitPhotoPanel::configure(const json& layout) {
    if(layout==layout_)return false;
    layout_=layout;
    nativeArtworkLoaded_=false;
    nativeArtwork_.reset();nativeInstruments_.reset();nativeGrips_={};nativeLegend_={};
    instrumentState_=json::object();
    dirty_=true;
    return true;
}
bool CockpitPhotoPanel::spatialRequested() const {
    return layout_.is_object()&&layout_.value("mount",std::string{})=="fighter";
}
std::shared_ptr<const render::NativeTexturePage> CockpitPhotoPanel::nativeArtwork() {
    if(nativeArtworkLoaded_)return nativeArtwork_;
    nativeArtworkLoaded_=true;
    if(!layout_.is_object())return {};
    nativeArtwork_=nativePhoto(loadPhoto(layout_.value("background",std::string{}),!spatialRequested()));
    if(!spatialRequested())nativeGrips_=loadPhoto(layout_.value("grips",std::string{}),false);
    return nativeArtwork_;
}

std::shared_ptr<const render::NativeTexturePage> CockpitPhotoPanel::nativeLegendLight(unsigned detent,float brightness) {
    const auto artwork=nativeArtwork();
    if(!artwork||!detent||detent>=nativeLegend_.size())return {};
    if(nativeLegend_[detent])return nativeLegend_[detent];
    // Emissive mask for the printed legends, separate from the faceplate.
    // Build once per detent so the panel stays in the common HDR light chain.
    const auto picture=QImage(artwork->rgba.data(),int(artwork->width),int(artwork->height),QImage::Format_RGBA8888);
    auto mask=picture.scaledToWidth(int(std::min(512u,artwork->width)),Qt::SmoothTransformation);
    const auto encode=[](float v) {
        const auto srgb=v<=.0031308f?12.92f*v:1.055f*std::pow(v,1.f/2.4f)-.055f;
        return uint8_t(std::lround(255.f*srgb));
    };
    for(int y=0;y<mask.height();++y) {
        auto* row=mask.scanLine(y);
        for(int x=0;x<mask.width();++x) {
            auto* rgba=row+4*x;
            const float luma=(.2126f*rgba[0]+.7152f*rgba[1]+.0722f*rgba[2])/255.f;
            const float distance=std::hypot(float(x)/mask.width()-.5f,float(y)/mask.height()-.37f);
            const float legend=std::clamp((luma-.5f)*2.75f,0.f,1.f);
            const float glow=brightness*legend*legend*std::max(0.f,1.f-distance);
            rgba[0]=encode(.092f*glow);rgba[1]=encode(.115f*glow);rgba[2]=encode(.060f*glow);rgba[3]=255;
        }
    }
    nativeLegend_[detent]=nativePhoto(mask);
    return nativeLegend_[detent];
}

std::shared_ptr<const render::NativeTexturePage> CockpitPhotoPanel::nativeInstruments(
    const json& sample,bool fresh,float lamp,float daylight,const std::array<std::string,2>& pages) {
    const auto artwork=nativeArtwork();
    if(!artwork||!layout_.contains("instruments"))return {};
    const bool spatial=spatialRequested();
    const auto pageFor=[&](const auto& item) {
        auto page=item.value("page",std::string("FLT"));
        if(spatial&&item.value("kind",std::string{})=="mfd") {
            const auto& selected=pages[item.value("id",std::string{})=="right_mfd"?1:0];
            if(!selected.empty())page=selected;
        }
        return page;
    };
    const auto light=int(16*std::clamp(daylight,0.f,1.f)+.5f);
    // Match the update key to displayed precision. The photograph stays on
    // its own device page when a gauge changes or the pilot moves their head.
    json state={{"fresh",fresh},{"lamp",lamp},{"day",light},{"pages",pages}};
    const auto remember=[&](const std::string& key,double precision) {
        const auto reading=measure(sample,key);
        state[key]=reading?json(std::round(*reading*precision)):json(nullptr);
    };
    for(const auto* key:{"yaw","pitch","roll","latitude","longitude","velocity.0","velocity.2",
        "position.1","engine.rpm_pct","engines.0.rpm_pct","engines.1.rpm_pct","flight_control.actual.throttle",
        "flight_control.actual.elevator","flight_control.actual.aileron"})remember(key,100.);
    const auto controls=sample.value("flight_control",json::object());
    const auto systems=controls.is_object()?controls.value("systems",json::object()):json::object();
    if(controls.is_object())state["mode"]=controls.value("mode",std::string{});
    state["systems"]=systems;
    for(const auto& item:layout_.at("instruments")) {
        const auto binding=item.value("binding",std::string{});
        if(!binding.empty())remember(binding,100.);
        if(pageFor(item)=="SYS")remember("sim_time",10.);
    }
    if(nativeInstruments_&&state==instrumentState_)return nativeInstruments_;
    instrumentState_=std::move(state);

    const int width=int(std::min(1024u,artwork->width));
    const int height=std::max(1,int(uint64_t(width)*artwork->height/artwork->width));
    QImage image(width,height,QImage::Format_RGBA8888);
    if(image.isNull())return {};
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing|QPainter::TextAntialiasing|QPainter::SmoothPixmapTransform);
    const float night=.39f+.40f*std::sqrt(std::clamp(lamp,0.f,1.f));
    const float gain=spatial?night+(1.f-night)*light/16.f:1.f;
    const auto ink=[&](int r,int g,int b){return QColor(int(gain*r),int(gain*g),int(gain*b));};
    const auto green=ink(171,235,184),lightInk=ink(213,230,222),amber=ink(255,197,116),shade=QColor(1,3,4);
    const auto relative=[&](const json& bounds) {
        const auto r=bounds.get<std::array<double,4>>();
        return QRectF(r[0]*width,r[1]*height,r[2]*width,r[3]*height);
    };
    const auto text=[&](QPointF at,const std::string& label,double pixels,const QColor& colour) {
        QFont font(QStringLiteral("Sans Serif"));
        font.setPixelSize(std::max(1,int(pixels+.5)));
        painter.setFont(font);painter.setPen(colour);
        painter.drawText(QRectF(at.x()-width*.5,at.y()-pixels,width,2*pixels),Qt::AlignCenter,
            QString::fromStdString(label));
    };
    const auto line=[&](QPointF a,QPointF b,const QColor& colour,double stroke=1.) {
        painter.setPen(QPen(colour,stroke));
        painter.drawLine(a,b);
    };
    for(const auto& item:layout_.at("instruments")) {
        const auto r=relative(item.at("rect"));
        const auto kind=item.at("kind").get<std::string>();
        const auto c=r.center();
        const auto point=[&](double u,double v){return QPointF(r.left()+u*r.width(),r.top()+v*r.height());};
        const double px=r.height()*.138;
        painter.save();
        painter.setClipRect(r);
        if(kind=="dial"||kind=="attitude"||kind=="compass") {
            const double radius=std::min(r.width(),r.height())*.46;
            const auto input=measure(sample,kind=="attitude"?"pitch":kind=="compass"?"yaw":
                item.value("binding",std::string{}));
            const auto bank=measure(sample,"roll");
            const auto polar=[&](double a,double scale=1.) {
                return c+QPointF(std::cos(a)*radius*scale,std::sin(a)*radius*scale);
            };
            painter.setPen(Qt::NoPen);painter.setBrush(shade);
            painter.drawEllipse(c,radius,radius);
            if(kind=="attitude"&&input&&bank) {
                constexpr double pi=3.141592653589793;
                const auto chord=std::asin(std::clamp(*input/33.,-.85,.85));
                for(bool sky:{true,false}) {
                    const double start=sky?pi-chord:chord,end=sky?2*pi+chord:pi-chord;
                    QPolygonF field;
                    for(int i=0;i<=24;++i)field<<polar(-*bank*radians+start+(end-start)*i/24.);
                    painter.setBrush(sky?ink(51,104,135):ink(107,77,56));painter.drawConvexPolygon(field);
                }
                line(c-QPointF(radius*.47,0),c+QPointF(radius*.47,0),lightInk,1.5);
            } else if(input) {
                const auto minimum=item.value("min",0.),maximum=item.value("max",100.);
                const auto t=std::clamp((*input*item.value("scale",1.)-minimum)/(maximum-minimum),0.,1.);
                const auto angle=(kind=="compass"?*input-90.:-225.+270.*t)*radians;
                line(c,polar(angle,.74),lightInk,1.5);
            } else text(c,"INOP",radius*.39,amber);
            for(int i=0;i<12;++i)line(polar(i*30*radians,.81),polar(i*30*radians,.91),lightInk);
        } else {
            painter.fillRect(r,shade);
            if(kind=="ded")text(c,"HDG "+valueText(measure(sample,"yaw"))+"   "+(fresh?"LIVE":"HOLD"),
                std::min(px*1.36,r.width()*.055),fresh?green:amber);
            else if(kind=="payload")text(c,"EO / IR IN QT CONSOLE",std::min(px,r.width()*.075),lightInk);
            else {
                const auto page=pageFor(item);
                text(point(.5,.14),kind=="pfd"?"PFD":page,px,green);
                const auto row=[&](double y,const char* label,const std::string& key,int precision=0) {
                    const auto reading=measure(sample,key);
                    text(point(.5,y),std::string(label)+"  "+valueText(reading,precision),
                        std::min(px,r.width()*.071),reading?lightInk:amber);
                };
                if(page=="CTRL") {
                    row(.36,"THR","flight_control.actual.throttle",2);
                    row(.56,"PITCH","flight_control.actual.elevator",2);
                    row(.76,"ROLL","flight_control.actual.aileron",2);
                    const auto mode=controls.is_object()?controls.value("mode",std::string{}):std::string{};
                    if(spatial&&!mode.empty())text(point(.5,.91),mode=="altitude_hold"?"HOLD ACTIVE":
                        mode=="manual"?"MANUAL":"OBSERVE",px*.64,green);
                } else if(page=="ENG") {
                    const bool multi=layout_.value("engine_count",1)>1;
                    row(.38,multi?"ENG 1 %":"RPM %",multi?"engines.0.rpm_pct":"engine.rpm_pct");
                    if(multi)row(.62,"ENG 2 %","engines.1.rpm_pct");
                } else if(page=="NAV") {
                    row(.4,"HDG","yaw");row(.63,"LAT","latitude",2);row(.83,"LON","longitude",2);
                } else if(page=="SYS") {
                    row(.40,"CLOCK s","sim_time",1);row(.66,"ROLL deg","roll",1);
                } else {
                    row(.37,"GS  KT","ground_speed_kt");row(.62,"LOC  M","position.1");row(.82,"HDG","yaw");
                    if(spatial)line(point(.08,.245),point(.92,.245),green,1.4);
                }
            }
        }
        painter.restore();
    }
    if(spatial&&systems.is_object()) {
        const auto marked=[&](double u,double v,const char* label,const QColor& colour) {
            text(QPointF(u*width,v*height),label,width*.010,colour);
        };
        const bool available=systems.value("available",false);
        const bool gear=available&&systems.value("gear_down",false);
        const double travel=measure(systems,"gear_extension").value_or(0.);
        const bool transit=available&&(gear?travel<1.:travel>0.);
        marked(.171,.505,"LDG GEAR",lightInk);
        marked(.172,.626,!available?"NO DATA":transit?"TRANSIT":gear?"DOWN / LOCK":"UP / LOCK",
            transit?amber:gear?green:lightInk);
        marked(.173,.354,"POS",available&&systems.value("nav_lights",false)?green:lightInk);
        marked(.173,.428,"LDG",available&&systems.value("landing_light_active",false)?green:
            available&&systems.value("landing_light",false)?amber:lightInk);
    }
    if(!spatial&&!nativeGrips_.isNull())for(bool stick:{false,true}) {
        auto rect=relative(layout_.at(stick?"stick":"throttle"));
        const auto actual=[&](const char* name){return measure(sample,std::string("flight_control.actual.")+name);};
        const double dx=stick?std::clamp(actual("aileron").value_or(0.),-1.,1.)*rect.width()*
            layout_.at("stick_travel_x").get<double>():0.;
        const double dy=stick?std::clamp(actual("elevator").value_or(0.),-1.,1.)*rect.height()*
            layout_.at("stick_travel_y").get<double>():
            (.5-std::clamp(actual("throttle").value_or(.5),0.,1.))*rect.height()*layout_.at("throttle_travel").get<double>();
        rect.translate(dx,dy);
        const double half=nativeGrips_.width()*.5;
        painter.drawImage(rect,nativeGrips_,QRectF(stick?half:0.,0.,half,nativeGrips_.height()));
    }
    painter.end();
    nativeInstruments_=nativePhoto(image,1);
    return nativeInstruments_;
}
}
