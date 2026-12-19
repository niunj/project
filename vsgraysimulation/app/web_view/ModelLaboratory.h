#pragma once

#include "ModelObservation.h"
#include <vsgraysim/scene_adapter/SceneMathBridge.h>
#include <vsg/maths/transform.h>
#include "viewport3d/ViewportContext.h"
#include "viewport3d/ViewportKit.h"
#include <vsgraysim/model_sdk/ModelExperiment.h>
#include <QColor>
#include <vsg/lighting/DirectionalLight.h>
#include <vsg/nodes/MatrixTransform.h>
#include <vsg/nodes/Switch.h>
#include <vsg/utils/Builder.h>

namespace vsgraysim::gui {

// Display-only geometry for the model studio. The existing sensor worker measures
// the authored target in isolation and never sees this geometry.
class ModelLaboratory {
public:
    ModelLaboratory(viewport3d::ViewportContext& context,const vsg::dvec3& radii,bool terrain):
        context_(context),radii_(radii),terrain_(terrain) {
        auto root=context_.worldRoot();
        normalLights_=vsg::Switch::create();
        normalLights_->addChild(true,ViewportKit::createDefaultLights());
        root->addChild(normalLights_);
        for (auto& lamp : lamps_) {
            lamp=vsg::DirectionalLight::create();
            lamp->intensity=0.f;
            root->addChild(lamp);
        }
    }

    void update(const nlohmann::json& camera,const vsg::dvec3& observer,const vsg::dmat4& pose) {
        const auto experiment=camera.value("model_experiment",nlohmann::json::object());
        const auto mode=experiment.value("mode","");
        const bool optical=mode=="optical";
        normalLights_->setAllChildren(!optical);
        for (size_t index=0;index<lamps_.size();++index) {
            auto& lamp=*lamps_[index];
            lamp.intensity=0.f;
            if (!optical) continue;
            const auto& input=experiment.at("lamps").at(index);
            lamp.direction=-simcore::toScene(modelDirection(input.at("azimuth_deg").get<double>(),input.at("elevation_deg").get<double>()));
            if (input.at("enabled").get<bool>()) lamp.intensity=float(input.at("irradiance_w_m2").get<double>()/260.);
        }
        const bool roomOn=!terrain_ && mode=="electromagnetic" && experiment.value("chamber",false);
        if (roomOn && !room_) createChamber();
        if (room_) {
            room_->setAllChildren(roomOn);
            studioWall_->matrix=vsg::rotate(std::atan2(observer.x,observer.z),0.,1.,0.);
        }
        wind_=mode=="dynamics" ? experiment.at("wind_mps").get<double>() : 0.;
        jet_=mode=="dynamics" && experiment.value("jet",false);
        if (animating()) {
            if (!flow_) createTraces();
            const auto from=simcore::toScene(modelDirection(experiment.at("azimuth_deg").get<double>(),0.));
            downstream_=-from;
            crosswind_=vsg::cross(downstream_,up_);
            const auto localPose=simcore::toBody(pose);
            const auto extent=[&](const vsg::dvec3& axis) {
                return std::max(.24,
                    radii_.x*std::abs(glm::dot(simcore::toBody(axis),rotateModelDirection(localPose,{1,0,0})))+
                    radii_.y*std::abs(glm::dot(simcore::toBody(axis),rotateModelDirection(localPose,{0,1,0})))+
                    radii_.z*std::abs(glm::dot(simcore::toBody(axis),rotateModelDirection(localPose,{0,0,1}))));
            };
            streamRadii_={extent(downstream_),extent(up_),extent(crosswind_)};
        }
        if (flow_) {
            flow_->children[0].mask=wind_>0. ? vsg::MASK_ALL : vsg::MASK_OFF;
            flow_->children[1].mask=jet_ ? vsg::MASK_ALL : vsg::MASK_OFF;
        }
    }

    bool animating() const { return wind_>0. || jet_; }

    void advance(double seconds) {
        if (wind_>0.) {
            const double advect=std::fmod(seconds*wind_*.065,3.6);
            for (size_t ray=0;ray<traces;++ray) {
                const double angle=double(ray%12)*vsg::PI/6.;
                const double radius=.28+double(ray/12)*.63;
                for (size_t dash=0;dash<dashes;++dash) {
                    const double along=std::fmod(double(dash)*3.6+double(ray%12)*.32+advect,14.4)-7.2;
                    const auto point=[&](double x) {
                        const double span=x/(streamRadii_.x+.8);
                        const double bypass=std::max(0.,1.5-radius)*std::exp(-span*span*2.1);
                        return downstream_*x + up_*((radius+bypass)*std::sin(angle)*streamRadii_.y)+
                               crosswind_*((radius+bypass)*std::cos(angle)*streamRadii_.z);
                    };
                    const auto i=2*(ray*dashes+dash);
                    (*traces_)[i]=vsg::vec3(point(along));
                    (*traces_)[i+1]=vsg::vec3(point(along+1.04));
                }
            }
            traces_->dirty();
        }
        if (jet_) {
            const double advect=std::fmod(seconds*(.85+.03*wind_),4.6);
            for (size_t ray=0;ray<jetDashes;++ray) {
                const double phase=double(ray)*2.399963229728653;
                const double along=std::fmod(ray*4.6/jetDashes+advect,4.6);
                const auto point=[&](double x) {
                    const double spread=.1+.2*x;
                    const double angle=phase+1.1*x;
                    return downstream_*(streamRadii_.x+.12+x)+
                           up_*(spread*std::sin(angle)-streamRadii_.y*.37+.07*x)+
                           crosswind_*(spread*std::cos(angle));
                };
                (*jetTraces_)[2*ray]=vsg::vec3(point(along));
                (*jetTraces_)[2*ray+1]=vsg::vec3(point(along+.29));
            }
            jetTraces_->dirty();
        }
    }

private:
    void createChamber() {
        room_=vsg::Switch::create();
        studioWall_=vsg::MatrixTransform::create();
        room_->addChild(true,studioWall_);
        auto builder=vsg::Builder::create();
        vsg::GeometryInfo panel;
        panel.position={0.f,1.25f,-8.75f};
        panel.dx={22.f,0.f,0.f}; panel.dy={0.f,14.f,0.f}; panel.dz={0.f,0.f,.25f};
        panel.color=vsg::vec4(.026f,.038f,.062f,1.f);
        studioWall_->addChild(builder->createBox(panel));
        vsg::GeometryInfo absorber;
        absorber.dx={.96f,0.f,0.f}; absorber.dy={0.f,.97f,0.f}; absorber.dz={0.f,0.f,1.34f};
        absorber.color=vsg::vec4(.08f,.13f,.22f,1.f);
        auto positions=vsg::vec3Array::create(21*13);
        for (uint32_t y=0;y<13;++y)
            for (uint32_t x=0;x<21;++x)
                positions->set(y*21+x,{float(x)-10.f,float(y)-4.75f,-7.96f});
        absorber.positions=positions;
        vsg::StateInfo instanced;
        instanced.instance_positions_vec3=true;
        studioWall_->addChild(builder->createCone(absorber,instanced));
        context_.worldRoot()->addChild(room_);
        context_.requestCompile();
    }

    void createTraces() {
        flow_=vsg::Switch::create();
        traces_=vsg::vec3Array::create(2*traces*dashes);
        jetTraces_=vsg::vec3Array::create(2*jetDashes);
        traces_->properties.dataVariance=jetTraces_->properties.dataVariance=vsg::DYNAMIC_DATA;
        flow_->addChild(true,ViewportKit::makeLineSegments(traces_,QColor("#75fff0"),{2.2f,true,false}));
        flow_->addChild(true,ViewportKit::makeLineSegments(jetTraces_,QColor("#ffd091"),{2.8f,true,false}));
        context_.worldRoot()->addChild(flow_);
        context_.requestCompile();
    }

    viewport3d::ViewportContext& context_;
    vsg::dvec3 radii_;
    bool terrain_;
    static constexpr size_t traces=36, dashes=4, jetDashes=38;
    const vsg::dvec3 up_{0.,1.,0.};
    vsg::dvec3 downstream_,crosswind_,streamRadii_;
    double wind_=0.;
    bool jet_=false;
    vsg::ref_ptr<vsg::Switch> normalLights_,room_,flow_;
    vsg::ref_ptr<vsg::MatrixTransform> studioWall_;
    vsg::ref_ptr<vsg::vec3Array> traces_,jetTraces_;
    std::array<vsg::ref_ptr<vsg::DirectionalLight>,model_sdk::studioLamps.size()> lamps_;
};
}
