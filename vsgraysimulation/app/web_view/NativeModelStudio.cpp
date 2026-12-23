#include "NativeModelStudio.h"
#include "ModelObservation.h"

#include <vsgraysim/earth/NativeModelPublication.h>
#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/earth/VoxelScene.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <numbers>
#include <stdexcept>

namespace vsgraysim::gui {
using earth::operator*;
namespace {
using namespace render;
using Json=nlohmann::json;
using Vec=glm::dvec3;
using Matrix=glm::dmat4;
constexpr VkExtent2D size{1040,1040};
constexpr float fov=36.f*std::numbers::pi_v<float>/180.f;
const Vec up{0,1,0};

NativeVec3 xyz(const Vec& v) {return {float(v.x),float(v.y),float(v.z)};}

NativeMatrix matrix(const Matrix& a) {
    NativeMatrix out;
    for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)out[c*4+r]=float(a[c][r]);
    return out;
}

Vec point(const NativeSurfaceVertex& v,const NativeMatrix& matrix) {
    Vec result;
    for(size_t a=0;a<3;++a)result[a]=double(matrix[a])*v.position[0]+double(matrix[4+a])*v.position[1]+
        double(matrix[8+a])*v.position[2]+matrix[12+a];
    return result;
}

class StudioSurface final : public earth::EarthSurfaceSnapshot {
public:
    explicit StudioSurface(const NativeVoxelScene& model) {
        for(const auto& draw:model.draws) {
            const auto& page=*model.geometry.at(draw.geometry);
            const auto base=uint32_t(vertices_.size());
            for(const auto& v:page.vertices)vertices_.push_back(point(v,draw.pose));
            for(const auto index:page.indices)indices_.push_back(base+index);
        }
    }
};

NativeVoxelScene originalModel(const Json& specification) {
    const auto asset=std::filesystem::path(specification.at("path").get<std::string>());
    const auto archive=asset.string()+".native.vxdraw";
    auto scene=std::filesystem::is_regular_file(archive)?readNativeVoxelScene(archive):
        earth::publishNativeModel(asset,specification.at("up_axis").get<std::string>());
    if(scene.draws.empty()||scene.ocean||!scene.solids.empty())
        throw std::runtime_error("expected an original model surface archive");
    return scene;
}

class StudioMesh {
public:
    void triangle(const Vec& a,const Vec& b,const Vec& c) {
        const auto n=xyz(glm::normalize(glm::cross(b-a,c-a)));
        for(const auto& p:{a,b,c}) {
            page.indices.push_back(uint32_t(page.vertices.size()));
            page.vertices.push_back({xyz(p),n,{0,0}});
        }
    }
    void quad(const Vec& a,const Vec& b,const Vec& c,const Vec& d) {triangle(a,b,c);triangle(a,c,d);}
    std::shared_ptr<const NativeGeometryPage> finish() {
        page.sphere=nativePageSphere(page);
        return std::make_shared<const NativeGeometryPage>(std::move(page));
    }
private:
    NativeGeometryPage page;
};

std::shared_ptr<const NativeGeometryPage> standMesh() {
    StudioMesh mesh;
    const auto edge=[](int i,double h){
        const auto a=2.*std::numbers::pi*i/64.;return Vec{5.2*std::cos(a),h,5.2*std::sin(a)};
    };
    for(int i=0;i<64;++i) {
        mesh.triangle({0,0,0},edge(i+1,0),edge(i,0));
        mesh.quad(edge(i,0),edge(i+1,0),edge(i+1,-.3),edge(i,-.3));
    }
    return mesh.finish();
}

std::shared_ptr<const NativeGeometryPage> chamberMesh() {
    StudioMesh mesh;
    for(int row=-4;row<=8;++row)for(int column=-10;column<=10;++column) {
        const Vec a{column-.5,row-.5,-8.7},b{column+.5,row-.5,-8.7};
        const Vec c{column+.5,row+.5,-8.7},d{column-.5,row+.5,-8.7};
        const Vec peak{double(column),double(row),-7.4};
        mesh.triangle(a,b,peak);mesh.triangle(b,c,peak);mesh.triangle(c,d,peak);mesh.triangle(d,a,peak);
    }
    return mesh.finish();
}

void addShape(NativeVoxelScene& scene,const char* name,std::shared_ptr<const NativeGeometryPage> page,
              const Matrix& pose,std::array<float,4> colour) {
    NativeSurfaceDraw draw;
    draw.object=name;
    draw.geometry=uint32_t(scene.geometry.size());
    draw.pose=matrix(pose);
    draw.tint=colour;
    draw.surface={1.f,.84f,0.f,0.f};
    scene.geometry.push_back(std::move(page));
    scene.draws.push_back(std::move(draw));
}

void line(NativeVoxelView& view,const Vec& a,const Vec& b,std::array<float,4> colour,float width) {
    view.overlayLines.push_back({xyz(a),xyz(b),colour,width});
}

void flow(NativeVoxelView& view,const Json& control,const Vec& radii,const Matrix& pose,double seconds) {
    const auto down=-modelDirection(control.at("azimuth_deg").get<double>(),0.);
    const auto cross=glm::cross(down,up);
    const auto support=[&](const Vec& axis){
        return std::max(.24,radii.x*std::abs(glm::dot(axis,rotateModelDirection(pose,{1,0,0})))+
            radii.y*std::abs(glm::dot(axis,rotateModelDirection(pose,{0,1,0})))+
            radii.z*std::abs(glm::dot(axis,rotateModelDirection(pose,{0,0,1}))));
    };
    const Vec envelope{support(down),support(up),support(cross)};
    const double wind=control.at("wind_mps").get<double>();
    if(wind>0.)for(size_t ray=0;ray<36;++ray) {
        const double angle=double(ray%12)*std::numbers::pi/6.;
        const double radius=.28+double(ray/12)*.63;
        const auto pointOnStream=[&](double x){
            const double span=x/(envelope.x+.8);
            const double bypass=std::max(0.,1.5-radius)*std::exp(-span*span*2.1);
            return down*x+up*((radius+bypass)*std::sin(angle)*envelope.y)+
                cross*((radius+bypass)*std::cos(angle)*envelope.z);
        };
        for(size_t dash=0;dash<4;++dash) {
            const auto x=std::fmod(double(dash)*3.6+double(ray%12)*.32+seconds*wind*.065,14.4)-7.2;
            line(view,pointOnStream(x),pointOnStream(x+1.04),{.18f,.92f,.86f,.92f},2.2f);
        }
    }
    if(control.value("jet",false))for(size_t ray=0;ray<38;++ray) {
        const auto x=std::fmod(ray*4.6/38.+seconds*(.85+.03*wind),4.6);
        const auto pointOnWake=[&](double u){
            const double spread=.1+.2*u,angle=double(ray)*2.399963229728653+1.1*u;
            return down*(envelope.x+.12+u)+up*(spread*std::sin(angle)-envelope.y*.37+.07*u)+cross*(spread*std::cos(angle));
        };
        line(view,pointOnWake(x),pointOnWake(x+.29),{1.f,.62f,.28f,.93f},2.8f);
    }
}

void studioLamps(NativeVoxelView& view,const Json& lamps) {
    view.sunlight={0,0,0};
    view.skyLight={.045f,.055f,.07f};
    for(const auto& lamp:lamps) {
        if(!lamp.at("enabled").get<bool>())continue;
        const auto d=modelDirection(lamp.at("azimuth_deg").get<double>(),lamp.at("elevation_deg").get<double>());
        constexpr float radius=36.f;
        const auto power=lamp.at("irradiance_w_m2").get<float>()/260.f*radius*radius;
        view.pointLights.push_back({xyz(d*double(radius)),{power,power,power},2.f,radius*3.f});
    }
}

}

struct NativeModelStudio::State {
    explicit State(const Json& spec):rotation(spec.at("rotation_deg")),terrain(spec.value("terrain",false)) {
        if(spec.at("representation")=="voxel") pendingVoxel.emplace(earth::VoxelScene::prepareImportAsync(unposedModelDefinition(spec)));
        else pendingOriginal=std::async(std::launch::async,[spec]{return originalModel(spec);});
    }
    Json rotation;
    bool terrain;
    std::optional<earth::VoxelScene::ImportPreparation> pendingVoxel;
    std::future<NativeVoxelScene> pendingOriginal;
    earth::VoxelSceneSnapshotPtr snapshot;
    earth::NativeVoxelPublication publisher{earth::NativeVoxelPublication::Solids::AllVolumes};
    std::shared_ptr<const earth::EarthSurfaceSnapshot> surface;
    NativeVoxelScene model;
    std::optional<NativeVoxelRenderer> renderer;
    Matrix base;
    Vec radii;
    std::shared_ptr<const NativeGeometryPage> stand,chamber;
    Json picked;
    std::optional<earth::VoxelSurfaceCell> cell;

    bool prepare() {
        if(renderer)return true;
        using namespace std::chrono_literals;
        earth::VoxelBounds bounds;
        if(pendingVoxel) {
            if(pendingVoxel->snapshot.wait_for(0ms)!=std::future_status::ready)return false;
            snapshot=pendingVoxel->snapshot.get();
            pendingVoxel.reset();
            const auto& object=snapshot->objects.at("preview");
            surface=earth::EarthSurfaceSnapshotPtr(snapshot,&object.surface());
            bounds=object.localBounds();
            model=publisher.update(snapshot);
        } else {
            if(pendingOriginal.wait_for(0ms)!=std::future_status::ready)return false;
            model=pendingOriginal.get();
            for(const auto& draw:model.draws)
                for(const auto& v:model.geometry.at(draw.geometry)->vertices)bounds.add(point(v,draw.pose));
        }
        const auto range=bounds.max-bounds.min;
        const auto span=std::max({range.x,range.y,range.z});
        if(!std::isfinite(span)||span<1.e-8)throw std::runtime_error("native model bounds are invalid");
        base=glm::scale(Matrix(1.),Vec(8./span))*earth::spatial::translation(-(bounds.max+bounds.min)*.5);
        radii=range*(4./span);
        stand=standMesh();
        renderer.emplace(size);
        return true;
    }

    void updatePick(const Json& camera,const Vec& eye,const Vec& observer,const Matrix& placement) {
        if(!camera.contains("pick_cell"))return;
        const auto& input=camera.at("pick_cell");
        if(picked.is_object()&&picked.at("seq")==input.at("seq"))return;
        picked={{"seq",input.at("seq")},{"cell",nullptr}};
        cell.reset();
        if(!snapshot)return;
        const auto right=glm::normalize(glm::cross(-observer,up));
        const auto screenUp=glm::cross(right,-observer);
        const auto scale=std::tan(double(fov)*.5);
        const auto direction=-observer+right*((2.*input.at("x").get<double>()-1.)*scale)
            +screenUp*((1.-2.*input.at("y").get<double>())*scale);
        const auto inverse=glm::inverse(placement);
        const auto local=rotateModelDirection(inverse,direction);
        cell=earth::pickVoxelSurfaceCell(snapshot->objects.at("preview"),inverse*eye,local,150.*glm::length(local));
        if(cell) {picked["cell"]=cell->index;picked["size_m"]=cell->size;}
    }

    void probeLines(NativeVoxelView& view,const Vec& observer,double distance,const Matrix& placement) {
        if(!surface)surface=std::make_shared<StudioSurface>(model);
        const auto inverse=glm::inverse(placement);
        const auto right=glm::normalize(glm::cross(-observer,up));
        const auto screenUp=glm::cross(right,-observer);
        const auto sensor=observer*180.;
        for(int y=-2;y<=2;++y)for(int x=-2;x<=2;++x) {
            const auto ray=glm::normalize(right*(x*1.20)+screenUp*(y*.78)-sensor);
            const auto localRay=rotateModelDirection(inverse,ray);
            const auto scale=glm::length(localRay);
            Vec p,normal;
            if(!surface->intersectLocal(inverse*sensor,localRay/scale,193.*scale,p,normal))continue;
            const auto hit=placement*p;
            const auto tip=hit-ray*.035;
            const double span=std::max(0.,(distance*.79-glm::dot(hit,observer))/-glm::dot(ray,observer));
            if(span<=.12)continue;
            line(view,hit-ray*span,tip,{.02f,.33f,.28f,1.f},2.f);
            line(view,tip-right*.065,tip+right*.065,{1.f,.42f,.13f,1.f},2.6f);
            line(view,tip-screenUp*.065,tip+screenUp*.065,{1.f,.42f,.13f,1.f},2.6f);
        }
    }
};

NativeModelStudio::NativeModelStudio(const Json& specification):state_(std::make_unique<State>(specification)) {}
foundation::DeviceId NativeModelStudio::deviceId() const {return state_->renderer->deviceId();}

NativeModelStudio::~NativeModelStudio()=default;

bool NativeModelStudio::animates(const Json& camera) {
    const auto input=camera.value("model_experiment",Json::object());
    return input.value("mode","")=="dynamics"&&(input.value("wind_mps",0.)>0.||input.value("jet",false));
}

const Json& NativeModelStudio::pick() const {return state_->picked;}

std::optional<NativeVoxelFrame> NativeModelStudio::render(const Json& camera,double seconds) {
    auto& state=*state_;
    if(!state.prepare())return std::nullopt;
    const auto observer=modelViewDirection(camera);
    const auto distance=std::clamp(13.8*camera.at("zoom").get<double>(),6.,32.);
    const auto eye=observer*distance;
    const auto rotation=modelRotation(camera,state.rotation);
    const auto placement=rotation*state.base;
    state.updatePick(camera,eye,observer,placement);
    auto scene=state.model;
    const auto transform=matrix(placement);
    for(auto& draw:scene.draws)draw.pose=multiplyNativeMatrices(transform,draw.pose);
    for(auto& solid:scene.solids)solid.pose=multiplyNativeMatrices(transform,solid.pose);
    addShape(scene,"display-stand",state.stand,earth::spatial::translation(0.,-state.radii.y-.08,0.),{.045f,.075f,.09f,1.f});
    auto view=nativePerspectiveView(xyz(eye),{0,0,0},fov,1.f,.08f,150.f);
    view.sunDirection=xyz(modelDirection(118.,47.));
    view.sunlight={1.35f,1.29f,1.21f};
    view.skyLight={.36f,.40f,.48f};
    const auto experiment=camera.value("model_experiment",Json::object());
    const auto mode=experiment.value("mode","");
    const auto lamps=mode=="optical"?experiment.at("lamps"):Json(nullptr);
    if(mode=="electromagnetic"&&!state.terrain&&experiment.value("chamber",false)) {
        if(!state.chamber)state.chamber=chamberMesh();
        addShape(scene,"display-chamber",state.chamber,earth::spatial::rotation(std::atan2(observer.x,observer.z),up),{.08f,.13f,.22f,1.f});
    } else if(mode=="optical")studioLamps(view,lamps);
    else if(mode=="dynamics"&&animates(camera))flow(view,experiment,state.radii,rotation,seconds);
    if(camera.value("radar_rays",false))state.probeLines(view,observer,distance,placement);
    if(state.cell) {
        const auto corner=[&](int i){return placement*(state.cell->center+Vec{(i&1)?.5:-.5,(i&2)?.5:-.5,(i&4)?.5:-.5}*state.cell->size);};
        for(int i=0;i<8;++i)for(int bit:{1,2,4})if(!(i&bit))line(view,corner(i),corner(i|bit),{1.f,.36f,.08f,1.f},2.7f);
    }
    return state.renderer->render(scene,view,NativeVoxelReadback::DisplayRgba8);
}

}
