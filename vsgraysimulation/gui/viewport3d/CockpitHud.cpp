#include "CockpitHud.h"

#include <QFontDatabase>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace vsgraysim::viewport3d {
namespace {

constexpr double radians=std::numbers::pi/180.;
using Colour=std::array<float,4>;

class HudDraw {
public:
    HudDraw(std::vector<render::NativeVoxelOverlayLine>& lines,QRectF clip)
        :lines_(lines),clip_(clip) {}

    void line(QPointF a,QPointF b,Colour colour,float width) {
        // Clip in screen space before batching so head turns do not send text or
        // ladder strokes through the combiner rim or outside the framebuffer.
        const QPointF direction=b-a;
        double first=0.,last=1.;
        const auto edge=[&](double p,double q) {
            if(std::abs(p)<1.e-12)return q>=0.;
            if(p<0.)first=std::max(first,q/p);
            else last=std::min(last,q/p);
            return first<=last;
        };
        if(!edge(-direction.x(),a.x()-clip_.left())||!edge(direction.x(),clip_.right()-a.x())||
           !edge(-direction.y(),a.y()-clip_.top())||!edge(direction.y(),clip_.bottom()-a.y())||
           lines_.size()>=render::maxNativeVoxelOverlayLines)return;
        const auto point=[](QPointF p){return std::array<float,3>{float(p.x()),float(p.y()),0.f};};
        lines_.push_back({point(a+direction*first),point(a+direction*last),colour,width,
                          render::NativeVoxelOverlaySpace::Pixels});
    }

    void text(QPointF centre,const QString& text,int height,Colour colour) {
        auto font=QFontDatabase::systemFont(QFontDatabase::FixedFont);
        font.setPixelSize(std::max(7,height));
        font.setWeight(QFont::DemiBold);
        const auto bounds=QFontMetrics(font).boundingRect(text);
        if(bounds.isEmpty()||bounds.width()>512||bounds.height()>96)return;
        QImage glyph(bounds.size()+QSize(4,4),QImage::Format_ARGB32_Premultiplied);
        glyph.fill(Qt::transparent);
        QPainter painter(&glyph);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(QPoint(2-bounds.left(),2-bounds.top()),text);
        painter.end();
        const int left=qRound(centre.x()-glyph.width()*.5),top=qRound(centre.y()-glyph.height()*.5);
        for(int y=0;y<glyph.height();++y) {
            const auto* row=reinterpret_cast<const QRgb*>(glyph.constScanLine(y));
            for(int x=0;x<glyph.width();) {
                const int alpha=(qAlpha(row[x])+8)/17;
                const int start=x++;
                while(x<glyph.width()&&(qAlpha(row[x])+8)/17==alpha)++x;
                if(!alpha)continue;
                auto ink=colour;
                ink[3]*=float(alpha)/15.f;
                line({left+start+.15,top+y+.5},{left+x-.15,top+y+.5},ink,1.f);
            }
        }
    }
private:
    std::vector<render::NativeVoxelOverlayLine>& lines_;
    QRectF clip_;
};

}

void appendFlightHud(const FlightHudInput& input,unsigned width,unsigned height,
                     std::vector<render::NativeVoxelOverlayLine>& lines) {
    if(width<250||height<160)return;
    const double focal=height*.5/std::tan(input.fovDeg*radians*.5);
    const double yaw=input.headYawDeg*radians,pitch=input.headPitchDeg*radians;
    const double cy=std::cos(yaw),sy=std::sin(yaw),cp=std::cos(pitch),sp=std::sin(pitch);
    const auto project=[&](double u,double v)->std::optional<QPointF> {
        const double x=u*input.glassHalfWidth,y=input.glassCentreY+v*input.glassHalfHeight,z=-input.glassDepth;
        const double rz=-sy*x+cy*z;
        const double depth=cp*rz-sp*y;
        if(depth>=-.04)return {};
        return QPointF(width*.5-(cy*x+sy*z)*focal/depth,height*.5+(cp*y+sp*rz)*focal/depth);
    };
    QRectF clip;
    for(double x:{-.92,.92})for(double y:{-.91,.91}) {
        const auto point=project(x,y);
        if(!point)return;
        clip=clip.united(QRectF(*point-QPointF(.01,.01),QSizeF(.02,.02)));
    }
    clip=clip.intersected({0.,0.,double(width),double(height)});
    if(clip.isEmpty())return;
    HudDraw draw(lines,clip);
    const auto ink=input.fresh?Colour{.27f,1.f,.42f,1.f}:Colour{1.f,.55f,.16f,1.f};
    constexpr Colour shadow{.004f,.013f,.014f,.85f};
    const auto stroke=[&](double x,double y,double u,double v) {
        const auto a=project(x,y),b=project(u,v);
        if(!a||!b)return;
        draw.line(*a,*b,shadow,3.f);
        draw.line(*a,*b,ink,1.45f);
    };
    const int font=std::clamp(qRound(focal*.054),10,23);
    const auto label=[&](double x,double y,const QString& text,double scale=1.) {
        if(const auto p=project(x,y)) {
            draw.text(*p+QPointF(1,1),text,qRound(font*scale),shadow);
            draw.text(*p,text,qRound(font*scale),ink);
        }
    };
    const int heading=(int(std::lround(std::remainder(input.headingDeg,360.)))+360)%360;
    label(0,.74,QStringLiteral("%1").arg(heading,3,10,QChar('0')));
    for(int i=-4;i<=4;++i)stroke(i*.14,.55,i*.14,i%2==0?.65:.60);
    stroke(0,.53,-.05,.47);
    stroke(0,.53,.05,.47);
    label(-.72,.16,QStringLiteral("GS"),.66);
    label(-.72,-.02,QString::number(input.groundSpeedKnots,'f',0),.87);
    label(.67,.16,input.ellipsoidHeight?QStringLiteral("ELL m"):QStringLiteral("LOC m"),.65);
    label(.67,-.02,QString::number(input.heightMetres,'f',0),.87);
    const double c=std::cos(input.rollDeg*radians),s=std::sin(input.rollDeg*radians);
    const double aspect=input.glassHalfWidth/input.glassHalfHeight;
    const auto ladder=[&](double a,double b,double y) {
        const double ax=a*c-y*s/aspect,ay=a*s*aspect+y*c;
        const double bx=b*c-y*s/aspect,by=b*s*aspect+y*c;
        if(std::max(std::abs(ax),std::abs(bx))<.48&&std::max(std::abs(ay),std::abs(by))<.45)
            stroke(ax,ay,bx,by);
    };
    for(int degrees=-85;degrees<=85;degrees+=5)if(std::abs(degrees-input.pitchDeg)<9) {
        const double y=.05+std::tan((degrees-input.pitchDeg)*radians)*input.glassDepth/input.glassHalfHeight;
        const double half=degrees==0?.42:.32;
        ladder(-half,-.12,y);
        ladder(.12,half,y);
    }
    stroke(-.13,.042,-.055,.042);
    stroke(.055,.042,.13,.042);
    stroke(-.055,.042,0,-.006);
    stroke(0,-.006,.055,.042);
    if(!input.fresh)label(0,-.72,QStringLiteral("DATA HOLD"),.67);
}

}
