#include "ProductViewport.h"
#include "platform_animation/PlatformAnimation.h"
#include <vsgraysim/core/ObjMesh.h>
#include <glm/gtc/matrix_transform.hpp>
#include <QImage>
#include <QDebug>
#include <fstream>
#include <set>

namespace vsgraysim::viewport3d {
namespace {
using Vec=glm::dvec3;
using Matrix=glm::dmat4;
using Page=render::NativeGeometryPage;
using Geometry=std::shared_ptr<const Page>;
Vec readPoint(const Json& p){
    const auto a=p.get<std::array<double,3>>();
    for(auto x:a)if(!std::isfinite(x))throw std::invalid_argument("Invalid joint position");
    return {a[0],a[1],a[2]};
}
Matrix translate(Vec p){return glm::translate(Matrix(1.),p);}
Matrix rotate(Vec pivot,Vec axis,double angle){
    return glm::translate(glm::rotate(translate(pivot),angle,axis),-pivot);
}
render::NativeMatrix native(const Matrix& transform){
    render::NativeMatrix result;
    for(int c=0;c<4;++c)for(int r=0;r<4;++r)result[4*c+r]=float(transform[c][r]);
    return result;
}
struct Belt {
    std::vector<Vec> points;
    std::vector<double> distance{0.};
    Geometry lug;
    unsigned count;
    explicit Belt(const Json& data){
        const double x=data.at("x"),width=data.at("width_m");
        if(!std::isfinite(width)||width<=0.)throw std::invalid_argument("Invalid belt width");
        for(const auto& p:data.at("outline_yz"))points.emplace_back(x,p.at(0).get<double>(),p.at(1).get<double>());
        if(points.size()<4)throw std::invalid_argument("Invalid belt outline");
        points.push_back(points.front());
        for(size_t i=1;i<points.size();++i){
            double length=glm::length(points[i]-points[i-1]);
            if(!std::isfinite(length)||length<1.e-6)throw std::invalid_argument("Invalid belt section");
            distance.push_back(distance.back()+length);
        }
        count=unsigned(std::clamp(std::round(distance.back()/.16),16.,168.));
        const Vec half(width*.45,.013,distance.back()/count*.265);
        auto page=std::make_shared<Page>();
        for(unsigned i=0;i<3;++i)for(double sign:{-1.,1.}){
            Vec n(0.),u(0.),v(0.);
            n[i]=sign;u[(i+1)%3]=1;v[(i+2)%3]=sign;
            const auto k=uint32_t(page->vertices.size());
            for(auto p:{n-u-v,n+u-v,n+u+v,n-u+v})
                page->vertices.push_back({{float(p.x*half.x),float(p.y*half.y),float(p.z*half.z)},
                    {float(n.x),float(n.y),float(n.z)},{}});
            page->indices.insert(page->indices.end(),{k,k+1,k+2,k,k+2,k+3});
        }
        lug=page;
    }
    Matrix sample(double s)const{
        s=std::fmod(s,distance.back());
        if(s<0.)s+=distance.back();
        auto i=std::min<size_t>(points.size()-2,std::upper_bound(distance.begin(),distance.end(),s)-distance.begin()-1);
        const auto along=glm::normalize(points[i+1]-points[i]);
        auto p=points[i]+along*(s-distance[i])+Vec(0,along.z,-along.y)*.008;
        return glm::rotate(translate(p),std::atan2(along.y,-along.z),Vec(1,0,0));
    }
};
}

// Display-only joint pages. The source volume and its collision handles stay in
// the immutable simulation snapshot. No additional simulation bodies are made.
struct ScenePlatformMotion::Rig {
    Geometry hull,turret,barrel;
    Vec turretPivot,barrelPivot;
    struct Wheel {Geometry mesh;Vec center;double radius;};
    std::vector<Wheel> wheels;
    std::vector<Belt> belts;
    std::shared_ptr<const render::NativeTexturePage> texture;
    std::unique_ptr<platform_animation::PlatformAnimation> animation=platform_animation::makePlatformAnimation("m1a2");

    explicit Rig(const std::filesystem::path& dir){
        std::ifstream in(dir/"m1a2-rig.json");
        const auto manifest=Json::parse(in);
        auto load=[&](std::string file)->Geometry{
            auto page=std::make_shared<Page>();
            for(const auto& part:loadObjMesh((dir/file).string())){
                const auto start=uint32_t(page->vertices.size());
                for(size_t i=0;i<part.positions.size();++i){
                    const auto p=part.positions[i],n=part.normals.at(i);
                    const auto uv=part.uvs.at(i);
                    page->vertices.push_back({{p.x,p.y,p.z},{n.x,n.y,n.z},{uv.x,1.f-uv.y}});
                }
                for(auto i:part.indices)page->indices.push_back(start+i);
                if(!texture&&!part.material.map_kd.empty()){
                    QImage image(QString::fromStdString((dir/part.material.map_kd).string()));
                    if(image.isNull())throw std::runtime_error("Missing rig texture");
                    image=image.convertToFormat(QImage::Format_RGBA8888);
                    render::NativeTexturePage pixels;
                    pixels.width=image.width();pixels.height=image.height();
                    pixels.rgba.assign(image.constBits(),image.constBits()+image.sizeInBytes());
                    texture=render::publishNativeTexturePage(std::move(pixels));
                }
            }
            if(page->indices.empty())throw std::runtime_error("No triangles in "+file);
            return page;
        };
        hull=load(manifest.at("hull"));turret=load(manifest.at("turret"));barrel=load(manifest.at("barrel"));
        turretPivot=readPoint(manifest.at("turret_pivot_m"));barrelPivot=readPoint(manifest.at("barrel_pivot_m"));
        for(const auto& w:manifest.at("wheels")){
            const double radius=w.at("radius_m");
            if(!std::isfinite(radius)||radius<=0.)throw std::invalid_argument("Invalid wheel radius");
            wheels.push_back({load(w.at("file")),readPoint(w.at("pivot_m")),radius});
        }
        for(const auto& track:manifest.at("tracks"))belts.emplace_back(track);
        if(wheels.empty()||belts.size()!=2)throw std::invalid_argument("Incomplete tracked rig");
    }
};

void ScenePlatformMotion::append(render::NativeVoxelScene& out,const earth::VoxelSceneSnapshot& snapshot,const Json& samples){
    poses.clear();
    std::set<std::string> used;
    if(samples.is_array())for(const auto& row:samples)try{
        if(!row.contains("presentation"))continue;
        const auto& sample=row.at("presentation");
        if(!sample.is_object()||sample.value("model","")!="m1a2"||sample.at("tick")!=snapshot.tick||
           sample.at("content_revision")!=snapshot.contentRevision)continue;
        const auto id=row.at("scene_object").get<std::string>();
        auto it=snapshot.objects.find(id);
        if(it==snapshot.objects.end()||it->second.role!="target"||poses.contains(id))continue;
        const double yaw=sample.at("yaw_deg"),pitch=sample.at("pitch_deg"),travel=sample.at("travel_m");
        const double scale=it->second.provenance.value("units_to_metres",1.);
        if(!std::isfinite(yaw)||!std::isfinite(pitch)||!std::isfinite(travel)||!std::isfinite(scale)||
            scale<=0||yaw < -90||yaw>90||pitch < -12||pitch>18)continue;
        const auto path=sample.at("rig").get<std::string>();
        used.insert(path);
        if(!rigs.contains(path))rigs.emplace(path,std::make_shared<Rig>(path));
        const auto& rig=*rigs.at(path);
        const auto base=glm::scale(it->second.pose(snapshot.tick,snapshot.fixedStep),Vec(scale));
        platform_animation::AnimationFrame frame;
        platform_animation::AnimationInput input;
        input.time=snapshot.timeSeconds();input.displayAngles={{glm::radians(yaw),glm::radians(pitch)}};
        rig.animation->sample(input,frame);
        Matrix turret(1.),elevation(1.);
        Pose pose;
        for(const auto& joint:frame.joints){
            const Vec axis(joint.axis[0],joint.axis[1],joint.axis[2]);
            if(joint.joint=="turret"){turret=rotate(rig.turretPivot,axis,joint.angle);pose.turretYaw=joint.angle;}
            if(joint.joint=="elevation"){elevation=rotate(rig.barrelPivot,axis,joint.angle);pose.barrelElevation=joint.angle;}
        }
        std::erase_if(out.draws,[&](const auto& d){return d.object==id;});
        std::erase_if(out.solids,[&](const auto& d){return d.object==id;});
        const uint32_t texture=rig.texture?uint32_t(out.textures.size()):UINT32_MAX;
        if(rig.texture)out.textures.push_back(rig.texture);
        auto publish=[&](Geometry geometry){
            out.geometry.push_back(geometry);
            return uint32_t(out.geometry.size()-1);
        };
        auto draw=[&](std::string name,uint32_t page,const Matrix& pose,bool pad=false){
            auto& d=out.draws.emplace_back();
            d.object=id+"/"+name;d.geometry=page;d.pose=native(base*pose);
            d.surface={1,.72f,0,0};
            if(pad)d.tint={.055f,.048f,.042f,1.f};
            else d.texture=texture;
        };
        draw("hull",publish(rig.hull),Matrix(1.));
        draw("turret",publish(rig.turret),turret);
        draw("barrel",publish(rig.barrel),turret*elevation);
        pose.trackDistance=travel/scale;
        pose.wheelAngle=pose.trackDistance/rig.wheels[std::min<size_t>(1,rig.wheels.size()-1)].radius;
        for(const auto& wheel:rig.wheels)
            draw("wheel-"+std::to_string(pose.animatedWheels++),publish(wheel.mesh),
                glm::rotate(translate(wheel.center),pose.trackDistance/wheel.radius,Vec(1,0,0)));
        unsigned pad=0;
        for(const auto& belt:rig.belts){
            const auto page=publish(belt.lug);
            for(unsigned i=0;i<belt.count;++i)
                draw("pad-"+std::to_string(pad++),page,belt.sample(pose.trackDistance+belt.distance.back()*i/belt.count),true);
        }
        poses.emplace(id,pose);
    }catch(const std::exception& e){qWarning()<<"Platform display skipped:"<<e.what();}
    std::erase_if(rigs,[&](const auto& item){return !used.contains(item.first);});
}
}
