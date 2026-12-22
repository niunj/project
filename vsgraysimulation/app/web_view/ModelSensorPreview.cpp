#include "ModelSensorPreview.h"
#include "ModelObservation.h"

#include <vsgraysim/engine/Project.h>
#include <vsgraysim/earth/VoxelSensorSession.h>
#include <vsgraysim/model_sdk/ModelExperiment.h>
#include <rocky_env/RadarSampling.h>
#include <rocky_env/SensorApi.h>
#include <QPainter>
#include <QPainterPath>
#include <QObject>
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <stdexcept>
#include <vector>

namespace vsgraysim::gui {
using earth::operator*;
namespace {
using namespace rockyenv::sensor;
using Json=nlohmann::json;
constexpr double radians=modelRadians;
constexpr uint32_t imageWidth=480, imageHeight=320;
constexpr uint32_t radarWidth=128, radarHeight=96;
const QColor ink("#e6eff3"), quiet("#a4b6c2"), background("#111b25"), grid("#354552");

BandType imageBand(const std::string& band) {
    if (band=="TV") return BandType::TV;
    if (band=="SWIR") return BandType::SWIR;
    if (band=="MWIR") return BandType::MWIR;
    if (band=="LWIR") return BandType::LWIR;
    throw std::invalid_argument("unsupported image preview band");
}

GpuAperture aperture(const glm::dvec3& aim, double azimuth, double elevation, double radius) {
    const auto towardObserver=modelDirection(azimuth,elevation);
    return {(aim+towardObserver*radius),(-towardObserver),
            std::abs(towardObserver.y)<.999999 ? glm::dvec3{0,1,0} : glm::dvec3{1,0,0}};
}

QImage panel() {
    QImage bitmap(1000,684,QImage::Format_RGB32);
    bitmap.fill(background);
    return bitmap;
}

void setText(QPainter& painter,int height,const QColor& color,bool heavy=false) {
    auto face=painter.font();
    face.setPixelSize(height);
    face.setBold(heavy);
    painter.setFont(face);
    painter.setPen(color);
}

QString sourceLabel(bool temporary) {
    return temporary ? QObject::tr("临时体素预览") : QObject::tr("已登记的体素几何");
}

QColor thermalColor(double t) {
    constexpr std::array<std::array<int,3>,6> colors{{
        {{22,23,55}},{{67,37,109}},{{142,45,113}},{{216,76,82}},{{251,145,79}},{{255,239,164}}
    }};
    const double offset=std::clamp(t,0.,1.)*(colors.size()-1);
    const auto lower=std::min(size_t(offset),colors.size()-2);
    const double mix=offset-lower;
    const auto channel=[&](int i) { return int(std::lround(colors[lower][i]*(1.-mix)+colors[lower+1][i]*mix)); };
    return {channel(0),channel(1),channel(2)};
}

GpuMeasurementProduct acquire(earth::VoxelScene& scene,earth::VoxelSensorSession& sensor,
                               const GpuAperture& view,const glm::dmat4& inversePose=glm::dmat4(1.),
                               const model_sdk::StudioLamp* lamp=nullptr) {
    const auto state=scene.snapshot();
    const double target=(state->tick+1)*state->fixedStep;
    scene.advanceTo(target,1);
    GpuMeasurementProduct product;
    sensor.advanceTo(target,[&](uint32_t,double){return view;},
        [&](uint32_t,double,const BandSpec& band) {
            auto response=clearSkyEnv(band,false);
            response.sigma_per_km=0.;
            response.path_radiance=0.;
            if (lamp) {
                response.sun_az_deg=lamp->azimuthDeg;
                response.sun_el_deg=lamp->elevationDeg;
                response.sun_irradiance=lamp->irradiance;
            }
            const auto sun=modelAspect(rotateModelDirection(inversePose,
                modelDirection(response.sun_az_deg,response.sun_el_deg)));
            response.sun_az_deg=sun.first;
            response.sun_el_deg=sun.second;
            return response;
        },[&](GpuMeasurementProduct&& result){product=std::move(result);});
    if (!product.width || !product.height) throw std::runtime_error("sensor preview did not publish a frame");
    return product;
}
}

ModelSensorPreview::ModelSensorPreview(const Json& specification) {
    const auto& preview=specification.at("sensor_preview");
    band_=preview.at("band").get<std::string>();
    product_=preview.at("product").get<std::string>();
    defaultPose_=specification.at("rotation_deg");
    temporaryVoxels_=preview.at("temporary_voxels").get<bool>();
    auto definition=unposedModelDefinition(specification);
    definition["fixed_step_seconds"]=.02;
    scene_=earth::VoxelScene::load(definition);
    engine::projects().applyLayout(*scene_,Json::object(),{{"preview",preview.at("binding")}});
    const auto& object=scene_->snapshot()->objects.at("preview");
    const auto bounds=object.localBounds();
    span_=std::max(.025,glm::length(bounds.max-bounds.min));
    const auto pose=object.pose(0,.02);
    aim_=pose*((bounds.min+bounds.max)*.5);
    for (size_t i=0;i<corners_.size();++i)
        corners_[i]=pose*glm::dvec3(i&1?bounds.max.x:bounds.min.x,i&2?bounds.max.y:bounds.min.y,
                                   i&4?bounds.max.z:bounds.min.z)-aim_;
    if (!std::isfinite(span_) || span_>(specification.value("terrain",false)?35000.:5000.))
        throw std::invalid_argument("unsupported model size for spectral preview");

    GpuSensorSpec spec;
    spec.id=1;
    spec.output=ProductStage::Scene;
    spec.period_seconds=.02;
    if (band_=="S" || band_=="C" || band_=="X" || band_=="Ku") {
        frequencyGhz_=band_=="S"?3.:band_=="C"?5.6:band_=="X"?9.6:15.;
        // Keep the complete target in the engine's coherent range gate.
        radarDistance_=std::min(16.*span_,97000.-.75*span_);
        spec.profile.width=radarWidth;
        spec.profile.height=radarHeight;
        spec.profile.fov_deg=2.*std::atan(.74*span_/radarDistance_)/radians;
        auto& q=spec.radar.emplace();
        q.width=radarWidth;
        q.height=radarHeight;
        q.fov_h_deg=spec.profile.fov_deg;
        q.fov_v_deg=2.*std::atan(.74*span_/radarDistance_*radarHeight/radarWidth)/radians;
        q.lambda=RadarSampling::lightSpeed/(frequencyGhz_*1e9);
        q.cpi_pulses=2;
        q.prf=100.;
        q.n_fast=128;
        q.range_min_m=radarDistance_-.75*span_;
        q.range_max_m=radarDistance_+.75*span_;
        q.bandwidth_hz=q.sample_rate_hz=RadarSampling::lightSpeed*(q.n_fast-1)/(3.02*span_);
        q.pulse_width_s=1./q.sample_rate_hz;
        q.beam_width_rad=.6;
        q.propagation=RadarPropagationModel::CoherentSurface;
        spec.echo_only=true;
    } else {
        spec.profile.width=imageWidth;
        spec.profile.height=imageHeight;
        spec.profile.fov_deg=36.;
        spec.profile.band=BandSpec::make(imageBand(band_));
        spec.profile.detector.integration_ms=5;
        if (band_=="MWIR" || band_=="LWIR") {
            // Stable blackbody-equivalent endpoints across camera angles.
            // Only the display curve changes, not the measured P0 samples.
            BandRadianceLut lut;
            if (!lut.build(spec.profile.band)) throw std::runtime_error("invalid thermal preview band");
            windowLow_=lut.exitance(285.f)/3.141592653589793;
            windowMid_=lut.exitance(300.f)/3.141592653589793;
            windowHigh_=lut.exitance(333.f)/3.141592653589793;
            spec.profile.width=768;
            spec.profile.height=512;
        }
    }
    scene_->setPaused(false);
    sensors_=std::make_unique<earth::VoxelSensorSession>(*scene_,std::vector{spec});
}

ModelSensorPreview::~ModelSensorPreview()=default;

QImage ModelSensorPreview::render(const Json& camera) {
    const auto inversePose=glm::inverse(modelRotation(camera,defaultPose_));
    const auto direction=rotateModelDirection(inversePose,modelViewDirection(camera));
    const auto [azimuth,elevation]=modelAspect(direction);
    if (product_=="rcs") return radar(azimuth,elevation);
    if (product_=="echo") return echo(azimuth,elevation);
    return image(direction,inversePose,camera.at("zoom").get<double>(),
        camera.value("model_experiment",Json::object()));
}

QImage ModelSensorPreview::image(const glm::dvec3& direction,const glm::dmat4& inversePose,double zoom,
                                 const Json& experiment) {
    const auto band=BandSpec::make(imageBand(band_));
    const bool visible=band.type==BandType::TV;
    const auto [azimuth,elevation]=modelAspect(direction);
    const auto up=rotateModelDirection(inversePose,{0,1,0});
    GpuAperture view{(aim_+direction),(-direction),(up)};
    const auto horizontal=glm::normalize(glm::cross(-direction,up));
    const auto vertical=glm::cross(horizontal,-direction);
    const double tanHorizontal=std::tan(18.*radians);
    const double tanVertical=tanHorizontal*imageHeight/imageWidth;
    double distance=.5*span_;
    for (const auto& corner : corners_) {
        const double extent=std::max(std::abs(glm::dot(corner,horizontal))/tanHorizontal,
                                     std::abs(glm::dot(corner,vertical))/tanVertical);
        distance=std::max(distance,1.16*extent-glm::dot(corner,-direction));
    }
    view.position=(aim_+direction*(distance*std::clamp(zoom,.65,2.)));
    const bool lampTest=visible && experiment.value("mode","")=="optical";
    const model_sdk::StudioLamp unlit{};
    auto product=acquire(*scene_,*sensors_,view,inversePose,lampTest ? &unlit : nullptr);
    int lampCount=0;
    if (lampTest) {
        const auto ambient=product.rgba;
        for (size_t pixel=0;pixel<product.rgba.size();pixel+=4)
            std::fill_n(product.rgba.data()+pixel,3,0.f);
        // The P0 response is linear in incident lamp irradiance; subtract the unchanged
        // sky response for every pass before summing the contributions of the lamps.
        for (const auto& light : experiment.at("lamps")) {
            const model_sdk::StudioLamp lamp{light.at("azimuth_deg").get<double>(),
                light.at("elevation_deg").get<double>(),light.at("irradiance_w_m2").get<double>()};
            if (!light.at("enabled").get<bool>() || lamp.irradiance==0.) continue;
            const auto illuminated=acquire(*scene_,*sensors_,view,inversePose,&lamp);
            if (illuminated.rgba.size()!=product.rgba.size())
                throw std::runtime_error("lamp measurements have different aperture dimensions");
            ++lampCount;
            for (size_t pixel=0;pixel<product.rgba.size();pixel+=4)
                for (size_t channel=0;channel<3;++channel)
                    product.rgba[pixel+channel]+=std::max(0.f,illuminated.rgba[pixel+channel]-ambient[pixel+channel]);
        }
    }
    const bool thermal=windowLow_>0. && windowHigh_>windowLow_;
    const double lowSpan=thermal?std::log(windowMid_/windowLow_):1.;
    const double highSpan=thermal?std::log(windowHigh_/windowMid_):1.;
    constexpr double swirRef=4.;
    const auto tone=[&](double value) {
        if (thermal) {
            const auto logRelative=std::log(std::max(value,windowLow_)/windowMid_);
            return .5+.5*logRelative/(value<windowMid_?lowSpan:highSpan);
        }
        return std::log1p(10.*std::max(0.,value)/swirRef)/std::log(81.);
    };
    double tempLow=std::numeric_limits<double>::infinity(),tempHigh=0.;
    QImage measurement(product.width,product.height,QImage::Format_RGB32);
    double low=std::numeric_limits<double>::infinity(), high=0.;
    size_t hits=0;
    for (uint32_t y=0;y<product.height;++y) {
        auto* line=reinterpret_cast<QRgb*>(measurement.scanLine(y));
        for (uint32_t x=0;x<product.width;++x) {
            const auto* pixel=&product.rgba.at(4*(size_t(y)*product.width+x));
            // P0 uses a dedicated miss range even when the sky radiance is zero.
            if (!(pixel[3]>0.f && pixel[3]<1e6f) || !std::isfinite(pixel[0])) { line[x]=background.rgb(); continue; }
            double value=std::max(0.f,pixel[0]);
            if (visible) {
                if (!std::isfinite(pixel[1]) || !std::isfinite(pixel[2])) { line[x]=background.rgb(); continue; }
                value=.2126*pixel[0]+.7152*pixel[1]+.0722*pixel[2];
                const auto channel=[](double radiance) {
                    radiance=std::max(0.,radiance);
                    return int(std::lround(255.*std::pow(radiance/(radiance+20.),1./2.2)));
                };
                line[x]=qRgb(channel(pixel[0]),channel(pixel[1]),channel(pixel[2]));
            } else line[x]=thermalColor(tone(value)).rgb();
            if (thermal && std::isfinite(pixel[1]) && pixel[1]>0) {
                tempLow=std::min(tempLow,double(pixel[1]));
                tempHigh=std::max(tempHigh,double(pixel[1]));
            }
            low=std::min(low,value);
            high=std::max(high,value);
            ++hits;
        }
    }
    auto bitmap=panel();
    QPainter painter(&bitmap);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    setText(painter,31,ink,true);
    painter.drawText(46,49,visible ? QObject::tr("可见光 RGB 辐亮度")
        : QObject::tr("%1 红外辐亮度").arg(QString::fromStdString(band_)));
    setText(painter,19,quiet);
    painter.drawText(46,75,QObject::tr("%1–%2 μm   ·   P0 波段积分   ·   %3")
        .arg(band.lambda_min*1e6,0,'g',3).arg(band.lambda_max*1e6,0,'g',3).arg(sourceLabel(temporaryVoxels_)));
    painter.drawImage(QRect(visible?131:105,96,738,492),measurement);
    if (!visible) {
        for (int i=0;i<280;++i) {
            painter.setPen(thermalColor(1.-double(i)/279.));
            painter.drawLine(862,168+i,883,168+i);
        }
        setText(painter,17,quiet);
        painter.drawText(897,174,QString::number(thermal?windowHigh_:swirRef*8,'g',3));
        painter.drawText(897,313,QString::number(thermal?windowMid_:swirRef*.8,'g',3));
        painter.drawText(897,452,QString::number(windowLow_,'g',3));
        painter.drawText(851,476,"W/(m²·sr)");
    }
    setText(painter,19,ink);
    painter.drawText(46,622,hits?(visible ? QObject::tr("模型像元 %1   ·   RGB 加权辐亮度 %2 至 %3 W/(m²·sr)")
        : QObject::tr("模型像元 %1   ·   辐亮度 %2 至 %3 W/(m²·sr)"))
        .arg(hits).arg(low,0,'g',5).arg(high,0,'g',5):QObject::tr("当前视口未命中模型"));
    setText(painter,18,quiet);
    auto detail=visible ? QObject::tr("方位 %1°   ·   仰角 %2°   ·   固定曝光")
        : QObject::tr("方位 %1°   ·   仰角 %2°   ·   固定波段色标   ·   热辐射查表 150–1500 K");
    detail=detail.arg(azimuth,0,'f',1).arg(elevation,0,'f',1);
    if (thermal && tempLow<=tempHigh)
        detail=QObject::tr("方位 %1°   ·   仰角 %2°   ·   固定辐亮度色标   ·   模型表温 %3 至 %4 °C")
            .arg(azimuth,0,'f',1).arg(elevation,0,'f',1).arg(tempLow-273.15,0,'f',1).arg(tempHigh-273.15,0,'f',1);
    if (lampTest) detail+=QObject::tr("   ·   %1 盏灯").arg(lampCount);
    painter.drawText(46,650,detail);
    return bitmap;
}

QImage ModelSensorPreview::echo(double azimuth,double elevation) {
    const auto product=acquire(*scene_,*sensors_,aperture(aim_,azimuth,elevation,radarDistance_));
    const auto rangeAt=[&](double index) {
        return product.range_min_m+index*RadarSampling::lightSpeed/(2.*product.sample_rate_hz);
    };
    const auto begin=product.iq.begin();
    const auto peak=std::max_element(begin,begin+product.width,[](auto a,auto b){return std::norm(a)<std::norm(b);});
    const double amplitude=std::abs(*peak);
    const double scale=amplitude>0. ? amplitude*1.12 : 1.;
    auto bitmap=panel();
    QPainter painter(&bitmap);
    painter.setRenderHint(QPainter::Antialiasing);
    setText(painter,32,ink,true);
    painter.drawText(46,48,QObject::tr("%1 波段雷达回波 · I/Q").arg(QString::fromStdString(band_)));
    setText(painter,21,quiet);
    painter.drawText(46,76,QObject::tr("%1 GHz   ·   P0 单站直达   ·   第 1 脉冲   ·   %2")
        .arg(frequencyGhz_,0,'g',4).arg(sourceLabel(temporaryVoxels_)));
    const QRectF plot(126,145,807,360);
    const auto yAt=[&](double value){return plot.center().y()-value/scale*plot.height()*.5;};
    for (int i=0;i<=4;++i) {
        const auto x=plot.left()+i*plot.width()/4.;
        const auto y=plot.top()+i*plot.height()/4.;
        painter.setPen(grid);
        painter.drawLine(QPointF(x,plot.top()),QPointF(x,plot.bottom()));
        painter.drawLine(QPointF(plot.left(),y),QPointF(plot.right(),y));
        setText(painter,20,quiet);
        painter.drawText(QRectF(x-45,plot.bottom()+8,90,26),Qt::AlignCenter,
                         QString::number(rangeAt(i*(product.width-1)/4.),'g',5));
        painter.drawText(QRectF(5,y-12,108,24),Qt::AlignVCenter|Qt::AlignRight,
                         QString::number(scale*(1.-i*.5),'g',3));
    }
    const auto drawTrace=[&](auto sample,const QColor& color,const QString& name,int legend,Qt::PenStyle style) {
        QPainterPath trace;
        for (uint32_t i=0;i<product.width;++i) {
            const QPointF point(plot.left()+i*plot.width()/(product.width-1),yAt(sample(product.iq.at(i))));
            if (i==0) trace.moveTo(point); else trace.lineTo(point);
        }
        painter.setPen(QPen(color,2.,style));
        painter.drawPath(trace);
        painter.drawLine(legend,116,legend+25,116);
        setText(painter,20,color,true);
        painter.drawText(legend+32,122,name);
    };
    drawTrace([](auto s){return std::abs(s);},QColor("#c8d5e2"),QObject::tr("包络 |I+jQ|"),516,Qt::DashLine);
    drawTrace([](auto s){return s.real();},QColor("#65e4cb"),QStringLiteral("I"),702,Qt::SolidLine);
    drawTrace([](auto s){return s.imag();},QColor("#ffd17c"),QStringLiteral("Q"),786,Qt::SolidLine);
    setText(painter,21,quiet);
    painter.drawText(126,122,QObject::tr("复采样幅值"));
    painter.drawText(QRectF(126,548,807,25),Qt::AlignCenter,QObject::tr("斜距 (m)"));
    setText(painter,21,ink,true);
    const double peakRange=rangeAt(std::distance(begin,peak));
    painter.drawText(46,610,amplitude>0. ? QObject::tr("峰值 %1   ·   斜距 %2 m   ·   往返延迟 %3 μs")
        .arg(amplitude,0,'g',5).arg(peakRange,0,'g',6).arg(2.e6*peakRange/RadarSampling::lightSpeed,0,'g',5)
        : QObject::tr("当前观测方向无可显示回波"));
    setText(painter,20,quiet);
    painter.drawText(46,647,QObject::tr("方位 %1°   ·   仰角 %2°   ·   采样率 %3 MHz   ·   无接收噪声")
        .arg(azimuth,0,'f',1).arg(elevation,0,'f',1).arg(product.sample_rate_hz*1e-6,0,'g',4));
    return bitmap;
}

double ModelSensorPreview::echoStrength(double azimuth,double elevation) {
    const auto product=acquire(*scene_,*sensors_,aperture(aim_,azimuth,elevation,radarDistance_));
    std::complex<double> coherent;
    for (uint32_t cell=0;cell<product.width;++cell) coherent+=product.iq.at(cell);
    const double normalization=4.*glm::pi<double>()*radarDistance_*radarDistance_/(span_*span_);
    return 20.*std::log10(std::max(1e-10,std::abs(coherent)*normalization));
}

QImage ModelSensorPreview::radar(double azimuth,double elevation) {
    constexpr double step=360./radarAspects;
    const double current=echoStrength(azimuth,elevation);
    const double sweepElevation=std::round(elevation*.5)*2.;
    if (sweepElevation!=sweepElevation_) {
        for (size_t i=0;i<sweep_.size();++i)
            sweep_[i]=echoStrength(i*step,sweepElevation);
        sweepElevation_=sweepElevation;
    }
    const auto maximum=std::max_element(sweep_.begin(),sweep_.end());
    const double top=std::max(0.,20.*std::ceil(std::max(*maximum,current)/20.));
    const double bottom=std::min(-100.,top-100.);
    const QPointF center(381,352);
    constexpr double radius=211.;
    const auto point=[&](double bearing,double fraction) {
        const double angle=bearing*radians;
        return center+QPointF(radius*fraction*std::sin(angle),-radius*fraction*std::cos(angle));
    };
    const auto strengthAt=[&](double bearing,double db) {
        return point(bearing,std::clamp((db-bottom)/(top-bottom),0.,1.));
    };
    auto bitmap=panel();
    QPainter painter(&bitmap);
    painter.setRenderHint(QPainter::Antialiasing);
    setText(painter,31,ink,true);
    painter.drawText(46,51,QObject::tr("%1 波段相对 RCS · 方位极图").arg(QString::fromStdString(band_)));
    setText(painter,19,quiet);
    painter.drawText(46,83,QObject::tr("%1 GHz   ·   模型局部坐标   ·   %2")
        .arg(frequencyGhz_,0,'g',4).arg(sourceLabel(temporaryVoxels_)));
    for (int i=1;i<=5;++i) {
        const double fraction=double(i)/5.;
        painter.setPen(grid);
        painter.drawEllipse(center,radius*fraction,radius*fraction);
        painter.setPen(quiet);
        painter.drawText(point(90.,fraction)+QPointF(5,-7),QString::number(bottom+(top-bottom)*fraction,'f',0));
    }
    for (int i=0;i<8;++i) {
        painter.setPen(grid);
        painter.drawLine(center,point(i*45.,1.));
        painter.setPen(quiet);
        const auto label=point(i*45.,1.13);
        painter.drawText(QRectF(label.x()-29,label.y()-13,58,26),Qt::AlignCenter,QString::number(i*45)+"°");
    }
    const QColor sweepColor("#65e4cb"), cursorColor("#ffd17c");
    QPainterPath trace;
    trace.moveTo(strengthAt(0.,sweep_.front()));
    for (size_t i=1;i<sweep_.size();++i) trace.lineTo(strengthAt(i*step,sweep_[i]));
    trace.closeSubpath();
    painter.setPen(QPen(sweepColor,2.8));
    painter.setBrush(QColor(101,228,203,32));
    painter.drawPath(trace);
    painter.setBrush(Qt::NoBrush);
    for (size_t i=0;i<sweep_.size();++i) painter.drawEllipse(strengthAt(i*step,sweep_[i]),2.5,2.5);
    painter.setPen(QPen(cursorColor,2.,Qt::DashLine));
    painter.drawLine(center,point(azimuth,1.));
    painter.setPen(QPen(background,2.));
    painter.setBrush(cursorColor);
    painter.drawEllipse(strengthAt(azimuth,current),6.,6.);
    setText(painter,23,cursorColor,true);
    painter.drawText(676,221,QObject::tr("当前方向 · GPU 采样"));
    setText(painter,34,ink,true);
    painter.drawText(676,270,current<=-200. ? QObject::tr("无可显示回波")
        : QObject::tr("%1 dB").arg(current,0,'f',1));
    setText(painter,19,quiet);
    painter.drawText(676,311,QObject::tr("方位 %1°  ·  仰角 %2°").arg(azimuth,0,'f',1).arg(elevation,0,'f',1));
    setText(painter,22,sweepColor,true);
    painter.drawText(676,367,QObject::tr("周向扫描"));
    setText(painter,19,quiet);
    painter.drawText(676,403,QObject::tr("扫描仰角 %1°  ·  间隔 %2°").arg(sweepElevation_,0,'f',0).arg(step,0,'f',0));
    if (*maximum>-200.) painter.drawText(676,435,QObject::tr("峰值 %1 dB  ·  %2°")
        .arg(*maximum,0,'f',1).arg(std::distance(sweep_.begin(),maximum)*step,0,'f',0));
    painter.drawText(676,467,QObject::tr("参考距离 %1 m").arg(radarDistance_,0,'g',5));
    painter.drawText(46,647,QObject::tr("单站相干直达回波 · 极径为相对 dB · 圆点为离散采样"));
    return bitmap;
}
}
