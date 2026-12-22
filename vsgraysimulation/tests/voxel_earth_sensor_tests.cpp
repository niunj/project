#include "voxel_earth_fixture.h"
#include "../src/earth/VoxelEquipmentEnvironment.h"
#include <fstream>
#include <vsgraysim/earth/VoxelSensorSession.h>
#include <rocky_env/SensorDevice.h>
#include <rocky_env/RadarDiffraction.h>
#include <iostream>
#include <map>
#include <set>
#include <cmath>
#include <complex>
#include <unistd.h>
namespace {
using namespace vsgraysim::earth;using namespace rockyenv::sensor;
void require(bool yes,const char* message){if(!yes)throw std::runtime_error(message);}

void coherentSurface(rockyenv::sensor::SensorDevicePtr device) {
    using json=nlohmann::json;
    const json plate={{"id","plate"},{"source",{{"type","box"},{"origin_m",{-3,-3,-1}},
        {"dimensions",{6,6,1}},{"cell_size_m",1}}},{"physics",{{"motion","static"}}},
        {"material",{{"radar",{{"dielectric_model",2},{"sigma0_db",0},{"surface_rough",0}}}}}};
    const json shield={{"id","shield"},{"role","terrain"},{"source",{{"type","box"},{"origin_m",{-3,-3,7}},
        {"dimensions",{6,6,1}},{"cell_size_m",1}}},{"physics",{{"motion","static"}}},
        {"material",{{"radar",{{"rcs_scale",0}}}}}};
    GpuSensorSpec coarse;
    coarse.id=1;coarse.period_seconds=.02;coarse.output=ProductStage::Scene;coarse.echo_only=true;
    coarse.profile.width=coarse.profile.height=1;coarse.profile.fov_deg=2;
    auto& model=coarse.radar.emplace();
    model.width=model.height=1;model.fov_h_deg=model.fov_v_deg=2;
    model.lambda=1;model.prf=100;model.cpi_pulses=2;model.n_fast=16;
    model.range_max_m=60;model.propagation=RadarPropagationModel::CoherentSurface;
    auto fine=coarse;
    fine.id=2;fine.profile.width=fine.profile.height=9;fine.radar->width=fine.radar->height=9;
    const auto capture=[&](json objects,glm::dvec3 eye={0,0,20}){
        auto scene=VoxelScene::load({{"format","voxel-scene-v1"},{"objects",std::move(objects)}});
        VoxelSensorSession measurement(*scene,{coarse,fine},device,"radar-surface-check");
        scene->setPaused(false);scene->advanceTo(.02,1);
        std::map<uint32_t,double> voltage;
        measurement.advanceTo(.02,[&](uint32_t,double){
            GpuAperture aperture;aperture.position=eye;aperture.forward=-glm::normalize(eye);aperture.up={0,1,0};
            return aperture;
        },{},[&](GpuMeasurementProduct&& product){
            std::complex<double> sum;
            for(uint32_t cell=0;cell<product.width;++cell)sum+=product.iq[cell];
            voltage[product.sensor_id]=std::abs(sum);
        });
        require(voltage.size()==2,"coherent surface fixture did not return both radar products");
        return voltage;
    };
    const auto visible=capture(json::array({plate}));
    const auto blocked=capture(json::array({plate,shield}));
    const double tangent=std::tan(glm::radians(1.));
    const double expected=tangent*tangent/glm::pi<double>();
    require(std::abs(visible.at(1)/expected-1.)<.001,"normal-incidence GPU plate differs from its projected footprint");
    std::complex<double> integrated;
    const double beamExponent=std::log(.5)/std::log(std::cos(model.beam_width_rad));
    for(int y=-4;y<=4;++y)for(int x=-4;x<=4;++x){
        const double perspective=std::sqrt(1.+(x*x+y*y)*std::pow(2.*tangent/9.,2));
        const double voltage=std::pow(perspective,-3.-beamExponent)/81.;
        const double phase=-4.*glm::pi<double>()*20.*(perspective-1.)/model.lambda;
        integrated+=std::polar(voltage,phase);
    }
    const double measuredRatio=visible.at(2)/visible.at(1),expectedRatio=std::abs(integrated);
    if(std::abs(measuredRatio-expectedRatio)>=.001)
        throw std::runtime_error("dense radar footprint ratio " + std::to_string(measuredRatio) +
                                 " differs from analytic " + std::to_string(expectedRatio));
    require(blocked.at(1)==0.&&blocked.at(2)==0.,"zero-backscatter terrain transmitted a direct target echo");
    auto dielectric=plate;
    dielectric["material"]["radar"].update({{"dielectric_model",0},{"dielectric_real",4}});
    const double cosIncidence=.5;
    const double slope=std::sqrt(4.0-1.0+cosIncidence*cosIncidence);
    const double fresnel=std::abs((cosIncidence-slope)/(cosIncidence+slope));
    const auto oblique=capture(json::array({dielectric}),{std::sqrt(300.),0,10});
    require(std::abs(oblique.at(1)/expected-fresnel)<.001,"GPU oblique dielectric return differs from scalar Fresnel reflection");
    std::cout<<"PASS: real Vulkan coherent plate, oblique Fresnel reflection, ray footprint and terrain shadow\n";
}

void exactCellPaint(rockyenv::sensor::SensorDevicePtr device) {
    using json=nlohmann::json;
    for (const auto* role : {"target","terrain"}) {
        const json object={{"id","specimen"},{"role",role},{"source",{{"type","box"},{"origin_m",{0,0,0}},
            {"dimensions",{2,1,1}},{"cell_size_m",1}}},{"physics",{{"motion","static"}}},
            {"material",{{"temperature_k",290},{"radar",{{"dielectric_model",2},{"surface_rough",0},{"sigma0_db",0}}}}}};
        auto scene=VoxelScene::load({{"format","voxel-scene-v1"},{"objects",json::array({object})}});
        const auto state=scene->snapshot();
        const auto& item=state->objects.at("specimen");
        const auto selected=pickVoxelSurfaceCell(item,{.5,9,.5},{0,-1,0},10.);
        const auto adjacent=pickVoxelSurfaceCell(item,{1.5,9,.5},{0,-1,0},10.);
        require(selected && adjacent && selected->index==std::array{0,0,0} &&
            adjacent->index==std::array{1,0,0},"surface picks must map to exact, distinct voxel indices");
        scene->edit(json::array({{{"kind","sensor_paint"},{"object","specimen"},{"patches",json::array({
            {{"region",{{"cell",selected->index}}},{"material",{{"temperature_k",420},{"radar",{{"rcs_scale",0}}}}}}
        })}}}),state->revision);
        scene=VoxelScene::load(scene->checkpoint());
        GpuSensorSpec ir;ir.id=1;ir.period_seconds=.02;ir.output=ProductStage::Scene;
        ir.profile.width=ir.profile.height=1;ir.profile.fov_deg=2;
        ir.profile.band=BandSpec::make(BandType::MWIR);ir.profile.detector.integration_ms=5;
        auto thermalNeighbor=ir;thermalNeighbor.id=2;
        auto radar=ir;radar.id=3;radar.echo_only=true;
        auto& echo=radar.radar.emplace();
        echo.width=echo.height=1;echo.fov_h_deg=echo.fov_v_deg=2;echo.lambda=1;echo.prf=100;
        echo.cpi_pulses=2;echo.n_fast=16;echo.range_max_m=60;
        echo.propagation=RadarPropagationModel::CoherentSurface;
        auto radarNeighbor=radar;radarNeighbor.id=4;
        VoxelSensorSession sensors(*scene,{ir,thermalNeighbor,radar,radarNeighbor},device,"exact-cell-paint");
        scene->setPaused(false);scene->advanceTo(.02,1);
        std::map<uint32_t,GpuMeasurementProduct> output;
        sensors.advanceTo(.02,[](uint32_t id,double) {
            return GpuAperture{{id%2?.5:1.5,9,.5},{0,-1,0},{0,0,-1}};
        },{},[&](GpuMeasurementProduct&& frame){output.emplace(frame.sensor_id,std::move(frame));});
        require(std::abs((output.at(1).rgba.at(1)-output.at(2).rgba.at(1))-130)<.01,
                "single-cell MWIR override must retain the 130 K contrast under the same ambient adjustment");
        const auto energy=[](const auto& data) {
            double sum=0;
            for (const auto& sample : data.iq) sum+=std::norm(sample);
            return sum;
        };
        require(energy(output.at(3))==0 && energy(output.at(4))>0,
            "single-voxel radar override must leave its neighbor scattering");
    }
    std::cout<<"PASS: exact target and terrain cell picks, persisted local thermal and radar effects\n";
}
}
void coastAtmosphere(const std::filesystem::path& path) {
    using json=nlohmann::json;
    auto doc=json::parse(std::ifstream(path));
    // The legacy measurement session explicitly excludes water. Exercise a
    // surveyed land tile, never substitute a flat plane for the coastal ocean.
    auto tiles=json::array();
    for(const auto& o:doc.at("objects"))if(o.at("id")=="coast-r03-c01")tiles.push_back(o);
    require(tiles.size()==1,"missing Kaikoura terrain");
    doc["objects"]=tiles;
    doc.erase("ocean");
    doc["weather"]={{"initial",{{"preset","clear"},{"temperature_k",293.15},{"relative_humidity",.2}}}};
    auto scene=VoxelScene::load(doc,path.string());
    auto state=*scene->snapshot();
    const glm::dvec3 pos{-300,1000,100};
    auto hit=raycastVoxelScene(state,pos,{0,-1,0},1500);
    require(bool(hit),"missing land surface");
    auto device=SensorDevice::create();
    std::vector<GpuSensorSpec> specs;
    for(uint32_t i=0;i<3;++i) {
        GpuSensorSpec ir;ir.id=i+1;ir.period_seconds=.02;ir.output=ProductStage::Scene;
        ir.profile.width=ir.profile.height=3;ir.profile.fov_deg=2;
        ir.profile.band=BandSpec::make(BandType::LWIR);ir.profile.detector.integration_ms=5;
        specs.push_back(ir);
    }
    VoxelSensorSession sensors(*scene,specs,device,"coast-science");
    scene->setPaused(false);scene->advanceTo(.02,1);
    std::map<uint32_t,GpuMeasurementProduct> products;
    auto weather=[&](uint32_t id,double t,const BandSpec& band){
        auto& initial=state.weather.initial;
        initial.humidity=id==2?.9:.2;
        auto ans=sampleEquipmentAtmosphere(state,pos,t,40000,band);
        require(ans.spectral_path[0]==1,"inactive spectral column");
        auto [tau,source]=sampleColumn(ans.spectral_path,0.,1000.);
        std::cout<<"equipment="<<id<<" humidity="<<initial.humidity<<" ground_tau_1km="<<std::exp(-tau)
                 <<" LTE_factor="<<source<<'\n';
        // Isolate table consumption. No change to scalar extinction, sun,
        // thermal state, sky or local cloud on the second instrument.
        ans.sigma_per_km=0;
        return ans;
    };
    sensors.advanceTo(.02,[&](uint32_t,double){return GpuAperture{pos,{0,-1,0},{0,0,-1}};},
        weather,[&](GpuMeasurementProduct&& p){products.emplace(p.sensor_id,std::move(p));});
    for(uint32_t i=1;i<=3;++i) {
        const auto& pixel=products.at(i).rgba;
        std::cout<<"LWIR "<<i<<" radiance="<<pixel.at(16)<<" range_m="<<pixel.at(19)*1000<<'\n';
        require(std::abs(pixel.at(19)*1000-hit->distance)<.01,"column changed the ground range");
        require(std::isfinite(pixel.at(16))&&pixel.at(16)>0,"invalid aperture radiance");
    }
    require(products.at(1).rgba==products.at(3).rgba,"unstable weather replay");
    require(std::abs(products.at(1).rgba[16]-products.at(2).rgba[16])>.0001,"GPU ignored humidity");
}

// Stationary Kaikoura scene. Freeze weather and solar time to isolate the
// thermal load, including cooldown. Read the physical P0 channel before AGC.
void coastThermal(const std::filesystem::path& root,const std::filesystem::path& output) {
    using json=nlohmann::json;
    const auto path=root/"models/Terrain/Regions/kaikoura/semantic/detail.vscene.json";
    auto doc=json::parse(std::ifstream(path));
    const auto catalog=json::parse(std::ifstream(root/"config/deployment/catalog.json"));
    const auto& models=catalog.at("models");
    auto tile=json();
    for(auto& item:doc.at("objects"))if(item.at("id")=="coast-r04-c00")tile=item;
    require(!tile.is_null(),"missing survey sector");
    tile["source"]["thermal_landcover"]="rgb-inferred-v2";
    const auto& wing=models.at("skywalker-x8");
    auto mesh=wing.at("source");
    mesh["path"]=(root/mesh.at("path").get<std::string>()).string();
    doc.erase("ocean");
    doc["objects"]=json::array({tile,{{"id","wing"},{"role","target"},{"source",mesh},
        {"position_m",{-500,114,300}},{"material",wing.at("material")},
        {"sensor_materials",wing.at("sensor_materials")},{"physics",{{"motion","static"}}}}});
    auto scene=VoxelScene::load(doc,path.string());
    const auto checkpoint=scene->checkpoint();
    const auto reopened=VoxelScene::load(checkpoint,path.string());
    const auto data=makeVoxelSceneSensorData(reopened->snapshot(),true);
    const auto original=makeVoxelSceneSensorData(scene->snapshot(),true);
    require(original.materials.size()==data.materials.size(),"material table changed on reload");
    for(size_t i=0;i<data.materials.size();++i) {
        const auto& a=data.materials[i];const auto& b=original.materials[i];
        require(a.thermal_surface==b.thermal_surface && a.thermal_source==b.thermal_source &&
            a.eps_mwir==b.eps_mwir && a.eps_lwir==b.eps_lwir,"thermal response lost on reload");
    }
    std::vector<GpuSensorSpec> specs;
    for(uint32_t id=1;id<=2;++id) {
        GpuSensorSpec ir;ir.id=id;ir.period_seconds=.02;ir.output=ProductStage::Scene;
        ir.profile.width=640;ir.profile.height=480;ir.profile.fov_deg=12;
        ir.profile.band=BandSpec::make(id==1?BandType::MWIR:BandType::LWIR);
        const auto& params=catalog.at("sensors").at(id==1?"survey-mwir-25":"survey-lwir-60").at("settings");
        const auto& det=params.at("detector");
        const auto& optics=params.at("optics");
        ir.profile.detector.integration_ms=det.at("integration_ms");
        ir.profile.detector.netd_mk=det.at("netd_mk");
        ir.profile.detector.bits=det.at("bits");
        ir.profile.optics.f_number=optics.at("f_number");
        ir.profile.optics.transmission=optics.at("transmission");
        ir.profile.optics.psf_sigma_px=optics.at("psf_sigma_px");
        specs.push_back(ir);
        ir.output=ProductStage::Image;ir.id=id+2;
        specs.push_back(ir);
        ir.profile.fov_deg=48;ir.id=id+4;
        specs.push_back(ir);
        ir.profile.fov_deg=12;ir.id=id+6;ir.output=ProductStage::Raw;
        specs.push_back(ir);
    }
    GpuSensorRuntime gpu;
    gpu.initialize(data.instances,data.materials,specs,false,SensorDevice::create(),&data.textures);
    auto truth=[&](uint32_t id,double,GpuAperture& a,std::vector<glm::dmat4>& poses,std::vector<bool>& visible) {
        a={{-500,id==5||id==6?200.:130.,300},{0,-1,0},{0,0,-1}};
        for(auto& instance:data.instances){poses.push_back(instance.transform);visible.push_back(instance.visible);}
    };
    std::filesystem::create_directories(output);
    std::vector<double> peak;
    unsigned tick=0;
    for(int seconds:{0,180,2400}) {
        auto weather=[&](uint32_t,double,const BandSpec& band) {
            auto e=clearSkyEnv(band,false);e.thermal_scene_seconds=seconds;e.thermal_local_hour=12;return e;
        };
        std::map<uint32_t,GpuMeasurementProduct> products;
        gpu.advanceTo(.02*++tick,truth,weather,[&](GpuMeasurementProduct&& p){products[p.sensor_id]=std::move(p);});
        if(seconds==180) {
            for(uint32_t id=3;id<=8;++id) {
                const auto& samples=products.at(id).rgba;
                require(samples.size()==640*480*4,"missing IR product");
                std::set<int> levels;
                size_t clipped=0;
                const std::string name=std::string(id%2?"mwir":"lwir")+(id>=7?"-raw":id>=5?"-land":"-wing");
                std::ofstream frame(output/(name+".pgm"),std::ios::binary);
                frame<<"P5\n640 480\n255\n";
                for(size_t i=0;i<samples.size();i+=4){
                    require(std::isfinite(samples[i]),"nonfinite detector output");
                    clipped+=samples[i]>=1.;
                    const int code=std::clamp(int(std::lround(samples[i]*255)),0,255);
                    levels.insert(code);
                    frame.put(char(code));
                }
                std::cout<<name<<" levels="<<levels.size()<<" saturated="<<clipped<<std::endl;
                require(bool(frame),"image capture failed");
                require(clipped<640*480/100 && levels.size()>(id>=7?8:80),
                    "clipped receiver or missing image detail");
            }
        }
        const auto& mw=products.at(1).rgba;const auto& lw=products.at(2).rgba;
        double cold=5000,hot=0,landMin=5000,landMax=0;
        size_t target=0,land=0;
        std::set<int> bins,emissivities;
        std::ofstream image(output/("surface-"+std::to_string(seconds)+".pgm"),std::ios::binary);
        image<<"P5\n640 480\n255\n";
        for(size_t i=0;i<mw.size();i+=4) {
            const double t=mw[i+1];
            require(std::isfinite(t)&&t>260&&t<360,"invalid surface temperature");
            require(std::abs(t-lw[i+1])<.01 && std::abs(mw[i+3]-lw[i+3])<1e-5,"bands disagree on geometry/temperature");
            require(mw[i]>0 && lw[i]>0 && mw[i+2]<lw[i+2],"invalid band radiance or emissivity");
            if(mw[i+3]<.025) {
                ++target;cold=std::min(cold,t);hot=std::max(hot,t);bins.insert(int(t*4));
            } else {
                ++land;landMin=std::min(landMin,t);landMax=std::max(landMax,t);
                emissivities.insert(int(lw[i+2]*10000));
            }
            image.put(char(std::clamp(std::lround((t-294.)*255./22.),0L,255L)));
        }
        require(bool(image),"thermal capture write failed");
        std::cout<<"t="<<seconds<<" target "<<target<<" px "<<cold<<".."<<hot<<" K bins="<<bins.size()
                 <<" terrain "<<land<<" px "<<landMin<<".."<<landMax<<" K eps bins="<<emissivities.size()<<std::endl;
        require(target>5000&&land>50000&&emissivities.size()>25,"missing target or fractional landcover");
        require(landMax-landMin>.5,"missing terrain thermal texture");
        if(seconds==180)require(bins.size()>20,"no spatial heat gradient");
        peak.push_back(hot);
    }
    require(peak[1]>peak[0]+1 && peak[1]>peak[2]+4,"heat source warm-up or cooling failed");
}

// Controlled single-object radiometry review. Fixed view and weather per model.
// The background is the receiver clear sky, not reconstructed terrain or water.
void thermalModels(const std::filesystem::path& root,const std::filesystem::path& output,
                   const std::string& only) {
    using json=nlohmann::json;
    struct View {std::string name;glm::dvec3 eye,centre;double fov;};
    const View views[]{
        {"f16",{14,7,-11},{0,.2,.4},44},
        {"ah64",{18.5,8,-10},{0,2.64,-1.15},54},
        {"g63",{5.8,2.96,4.25},{0,.9,.1},44},
        {"survey-vessel",{218,95,91},{0,10,0},44},
        {"skywalker-x8",{1.41,2.12,1.81},{0,.07,0},49}
    };
    const auto catalog=json::parse(std::ifstream(root/"config/deployment/catalog.json"));
    auto device=SensorDevice::create();
    std::filesystem::create_directories(output);
    size_t measured=0;
    for(const auto& item:views) {
        if(!only.empty()&&item.name!=only)continue;
        const auto& model=catalog.at("models").at(item.name);
        auto mesh=model.at("source");
        mesh["path"]=(root/mesh.at("path").get<std::string>()).string();
        const json specimen={{"id",item.name},{"role","target"},{"source",mesh},
            {"material",model.at("material")},{"sensor_materials",model.at("sensor_materials")},
            {"physics",{{"motion","static"}}}};
        auto scene=VoxelScene::load({{"format","voxel-scene-v1"},{"objects",json::array({specimen})}});
        auto data=makeVoxelSceneSensorData(scene->snapshot());
        const auto& skin=*data.instances.at(0).geometry;
        size_t smooth=0;
        for(auto v:skin.normals)if(v.w>1.)++smooth;
        std::cout<<item.name<<" vertices="<<skin.positions.size()<<" interpolated="<<smooth
            <<" palette="<<data.materials.size()<<std::endl;
        require(smooth>20,"heat sources missed the exterior");
        std::vector<GpuSensorSpec> specs;
        for(uint32_t id=1;id<=2;++id) {
            GpuSensorSpec s;s.id=id;s.period_seconds=.02;s.output=ProductStage::Scene;
            s.profile.width=960;s.profile.height=640;s.profile.fov_deg=item.fov;
            s.profile.band=BandSpec::make(id==1?BandType::MWIR:BandType::LWIR);
            const auto& params=catalog.at("sensors").at(id==1?"survey-mwir-25":"survey-lwir-60").at("settings");
            const auto& optics=params.at("optics");const auto& detector=params.at("detector");
            s.profile.optics.f_number=optics.at("f_number");
            s.profile.optics.transmission=optics.at("transmission");
            s.profile.optics.psf_sigma_px=optics.at("psf_sigma_px");
            s.profile.detector.integration_ms=detector.at("integration_ms");
            s.profile.detector.netd_mk=detector.at("netd_mk");
            s.profile.detector.bits=detector.at("bits");
            specs.push_back(s);
            s.id+=2;s.output=ProductStage::Image;specs.push_back(s);
            s.id+=2;s.output=ProductStage::Raw;specs.push_back(s);
        }
        GpuSensorRuntime gpu;
        gpu.initialize(data.instances,data.materials,specs,false,device,&data.textures);
        const auto truth=[&](uint32_t,double,GpuAperture& a,std::vector<glm::dmat4>& poses,std::vector<bool>& visible) {
            a={item.eye,glm::normalize(item.centre-item.eye),{0,1,0}};
            for(auto& instance:data.instances){poses.push_back(instance.transform);visible.push_back(instance.visible);}
        };
        const auto weather=[](uint32_t,double,const BandSpec& band) {
            auto e=clearSkyEnv(band,false);e.thermal_scene_seconds=180;e.thermal_local_hour=12;return e;
        };
        std::map<uint32_t,GpuMeasurementProduct> frames;
        gpu.advanceTo(.02,truth,weather,[&](GpuMeasurementProduct&& p){frames[p.sensor_id]=std::move(p);});
        for(unsigned band=1;band<=2;++band) {
            const auto& surface=frames.at(band).rgba;
            const auto& image=frames.at(band+2).rgba;
            const auto& raw=frames.at(band+4).rgba;
            const auto label=item.name+(band==1?"-mwir":"-lwir");
            require(surface.size()==960*640*4 && image.size()==surface.size() && raw.size()==surface.size(),"missing model capture");
            std::ofstream file(output/(label+".pgm"),std::ios::binary);
            file<<"P5\n960 640\n255\n";
            unsigned hits=0,clipped=0;
            double tMin=5000,tMax=0;
            std::set<int> levels;
            for(size_t i=0;i<image.size();i+=4) {
                require(std::isfinite(image[i]) && std::isfinite(surface[i+1]),"non-finite IR");
                const int code=std::clamp(int(std::lround(image[i]*255)),0,255);
                file.put(char(code));
                if(surface[i+3]>=1.e3)continue;
                const double t=surface[i+1];
                require(std::abs(t-frames.at(1).rgba[i+1])<.01,"inconsistent cross-band temperature");
                ++hits;clipped+=raw[i]>=1.;levels.insert(code);
                tMin=std::min(tMin,t);tMax=std::max(tMax,t);
            }
            std::cout<<label<<" surface_px="<<hits<<" K="<<tMin<<".."<<tMax<<" levels="<<levels.size()
                     <<" raw_clipped="<<clipped<<std::endl;
            require(file.good()&&hits>1000&&tMax>tMin+3,"missing visible surface temperature gradient");
            require(levels.size()>100&&clipped==0,"thermal model lost contrast or clipped RAW");
        }
        ++measured;
    }
    require(measured>0,"unknown thermal model");
}

int main(int argc,char** argv)try {
    if((argc==4||argc==5) && std::string(argv[1])=="--thermal-models") {
        thermalModels(std::filesystem::absolute(argv[2]),argv[3],argc==5?argv[4]:"");
        return 0;
    }
    if(argc==4 && std::string(argv[1])=="--thermal-coast") {
        coastThermal(std::filesystem::absolute(argv[2]),argv[3]);
        return 0;
    }
    if(argc==3&&std::string(argv[1])=="--science-coast"){
        coastAtmosphere(std::filesystem::absolute(argv[2]));
        return 0;
    }
    const auto edge=RadarKnifeEdgeLoss::estimate(0.,500.,500.,.03);
    require(std::abs(edge.oneWayPowerDb-6.03)<.03&&std::abs(edge.reciprocalRoundTripVoltage()-.25)<.003,
            "grazing knife edge does not match the analytic single-edge loss");
    require(RadarKnifeEdgeLoss::estimate(-10.,500.,500.,.03).oneWayPowerDb==0.&&
            RadarKnifeEdgeLoss::estimate(2.,500.,500.,.03).oneWayPowerDb>edge.oneWayPowerDb,
            "knife-edge loss does not distinguish clear and blocked paths");
    std::string pattern="/tmp/vsgraysim_earth_measurement_XXXXXX";auto* made=mkdtemp(pattern.data());require(made,"Earth GPU scratch");
    const std::filesystem::path root=made;
    try {
        auto document=earth_fixture::create(root);document["events"]={
            {{"kind","terrain_mode"},{"object","earth"},{"tick",1},{"mode","voxel"}},
            {{"kind","damage"},{"object","earth"},{"tick",2},{"space","object"},{"point_m",{0,1,0}},{"radius_m",1.6}},
            {{"kind","terrain_mode"},{"object","earth"},{"tick",3},{"mode","hd"}},
            {{"kind","damage"},{"object","earth"},{"tick",5},{"space","object"},{"point_m",{0,0,0}},{"radius_m",100}}};
        auto scene=VoxelScene::load(document,(root/"earth.vscene.json").string());
        const auto owner=SensorDevice::create();
        coherentSurface(owner);
        exactCellPaint(owner);
        GpuSensorSpec ir;ir.id=81;ir.period_seconds=.02;ir.output=ProductStage::Scene;
        ir.profile.width=9;ir.profile.height=7;ir.profile.fov_deg=8;ir.profile.detector.integration_ms=5;ir.profile.band=BandSpec::make(BandType::MWIR);
        auto north=ir;north.id=82;north.profile.band=BandSpec::make(BandType::TV);auto south=north;south.id=83;
        auto crossing=ir;crossing.id=85;crossing.period_seconds=.03;crossing.profile.detector.integration_ms=20;
        auto radar=ir;radar.id=84;radar.echo_only=true;RadarChainParams parameters;
        parameters.width=9;parameters.height=7;parameters.n_fast=128;parameters.cpi_pulses=2;parameters.prf=80;parameters.range_max_m=30;parameters.beam_width_rad=.3;parameters.terrain_footprint=true;
        parameters.propagation=RadarPropagationModel::CoherentSurface;
        parameters.fov_h_deg=radar.profile.fov_deg;
        parameters.fov_v_deg=2.*std::atan(std::tan(glm::radians(parameters.fov_h_deg)*.5)*7./9.)*180./glm::pi<double>();
        radar.radar=parameters;
        VoxelSensorSession measurements(*scene,{ir,north,south,radar,crossing},owner);
        std::map<uint32_t,std::vector<GpuMeasurementProduct>> products;
        auto aperture=[](uint32_t id,double){GpuAperture a;a.position={.25,8,id==82?-2.2:(id==83?2.2:.25)};a.forward={0,-1,0};a.up={0,0,-1};return a;};
        auto environment=[](uint32_t,double,const BandSpec&){EnvAnswer e;e.sigma_per_km=0;e.sky_radiance=0;e.sun_irradiance=100;e.sun_el_deg=90;e.sun_az_deg=0;return e;};
        auto sink=[&](GpuMeasurementProduct&& p){products[p.sensor_id].push_back(std::move(p));};
        scene->setPaused(false);const auto before=scene->checkpoint();const auto history=scene->history();
        scene->addPublicationParticipant("zz-failure",[](auto){throw std::runtime_error("injected terrain texture consumer failure");});
        bool rejected=false;try{scene->advanceTo(.02);}catch(const std::exception&){rejected=true;}
        require(rejected&&scene->checkpoint()==before&&scene->history()==history&&measurements.contentRevision()==1&&products.empty(),"failed Earth mode/texture preparation consumed truth or sensor time");
        scene->removePublicationParticipant("zz-failure");
        for(int tick=1;tick<=7;++tick){scene->advanceTo(tick*.02,1);measurements.advanceTo(tick*.02,aperture,environment,sink);}
        const size_t center=(3*9+4)*4;require(products[81].size()==7,"terrain geometry switches changed IR cadence");
        for(const auto& image:products[81]) {
            const double time=.5*(image.start_time+image.end_time);const auto state=scene->sample(time);const auto a=aperture(81,time);
            const auto hit=raycastVoxelScene(*state,(a.position),(a.forward),30);
            require(bool(hit)==(image.rgba[center+1]>1),"Earth GPU thermal visibility disagrees with historical physical geometry");
            if(hit) {
                require(std::abs(image.rgba[center+1]-314)<.1,"Earth material temperature changed across terrain geometry replacement");
                require(std::abs(image.rgba[center+2]-.83)<.001,"Earth emissivity lost");
                require(std::abs(image.rgba[center+3]*1000-hit->distance)<.003,"Earth GPU/Bullet canonical geometry distance mismatch");
            }
        }
        require(products[81][1].rgba[center+3]<products[81][2].rgba[center+3]-.001,"excavation did not change actual measured range");
        auto linear=[](double n){n/=255;return n<=.04045?n/12.92:std::pow((n+.055)/1.055,2.4);};
        const auto& r=products[82][0].rgba;const auto& b=products[83][0].rgba;
        require(r[center+1]>0&&std::abs(r[center]/r[center+1]-linear(220)/linear(80))<.25,"TV north imagery is reversed or sRGB was used as physical albedo");
        require(b[center+2]>b[center+1]*5&&b[center+2]>b[center]*20,"TV south imagery georeferencing mismatch");
        require(products[82][5].rgba[center]+products[82][5].rgba[center+1]+products[82][5].rgba[center+2]<1e-5,"destroyed terrain survived in TV sensor textures/geometry");
        const auto& echoes=products[84];require(echoes.size()==2&&echoes[0].frame_id==3&&echoes[1].frame_id==4,"cross-boundary terrain CPI was fabricated or frame IDs reset");
        double energy=0,empty=0;for(const auto& value:echoes[0].iq)energy+=std::norm(value);for(const auto& value:echoes[1].iq)empty+=std::norm(value);
        require(energy>0&&empty==0,"terrain radar echo used stale geometry after complete destruction");
        const double centerTime=echoes[0].start_time+1/parameters.prf;
        const auto station=aperture(84,centerTime).position;
        const auto measuredScene=scene->sample(centerTime);
        size_t groundHits=0;
        for(const auto& sample:echoes[0].terrain_footprint)if(sample.w>0.f){
            const glm::dvec3 delta{sample.x,sample.y,sample.z};const auto range=glm::length(delta);
            const auto hit=raycastVoxelScene(*measuredScene,(station),(delta/range),parameters.range_max_m);
            require(hit&&std::abs(hit->distance-range)<.004,"terrain overlay point disagrees with canonical ray distance");
            ++groundHits;
        }
        require(groundHits>0&&!echoes[1].terrain_footprint.empty()&&std::none_of(echoes[1].terrain_footprint.begin(),echoes[1].terrain_footprint.end(),[](auto sample){return sample.w>0.f;}),
                "terrain footprint missing or keeps ghosts of removed ground");
        require(measurements.rejectedSceneWindows()>=3&&measurements.contentRevision()==scene->snapshot()->contentRevision,"terrain topology validity/gating counters lost");
        // HD and smooth-voxel triangles retain exact backing-cell ownership.
        // Per-cell spectral properties must survive mode switches and crater cuts.
        auto spectralDoc=earth_fixture::create(root);
        spectralDoc["objects"][0]["sensor_materials"]={
            {"palette",{{{"temperature_k",310},{"eps_mwir",.6}},{{"temperature_k",370},{"eps_mwir",.9}}}},
            {"regions",{{{"min_m",{0,-10,-10}},{"max_m",{10,10,10}},{"material",1}}}}};
        spectralDoc["events"]={{{"kind","terrain_mode"},{"object","earth"},{"tick",2},{"mode","voxel"}},
            {{"kind","damage"},{"object","earth"},{"tick",3},{"space","object"},{"point_m",{2.25,1,.25}},{"radius_m",.6}},
            {{"kind","terrain_mode"},{"object","earth"},{"tick",4},{"mode","hd"}}};
        auto spectral=VoxelScene::load(spectralDoc,(root/"spectral.vscene.json").string());auto left=ir;left.id=91;auto right=ir;right.id=92;
        VoxelSensorSession cellMeasurements(*spectral,{left,right},owner,"earth-cell-materials");size_t checked=0;
        auto probe=[](uint32_t id,double){GpuAperture a;a.position={id==91?-2.25:2.25,8,.25};a.forward={0,-1,0};a.up={0,0,-1};return a;};spectral->setPaused(false);
        for(int tick=1;tick<=5;++tick){spectral->advanceTo(tick*.02,1);cellMeasurements.advanceTo(tick*.02,probe,environment,[&](GpuMeasurementProduct&& p){
            const auto t=.5*(p.start_time+p.end_time);auto state=spectral->sample(t);const auto a=probe(p.sensor_id,t);const auto hit=raycastVoxelScene(*state,(a.position),(a.forward),30);
            require(hit&&std::abs(p.rgba[center+3]*1000-hit->distance)<.003,"cell-material Earth GPU/collision geometry mismatch");
            require(std::abs(p.rgba[center+1]-(p.sensor_id==91?310:370))<.1,"Earth local cell temperature lost across mode/damage");
            require(std::abs(p.rgba[center+2]-(p.sensor_id==91?.6:.9))<.001,"Earth per-band cell emissivity ignored");++checked;});}
        require(checked==10,"Earth per-cell measurements changed cadence");
        VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(owner->physical(),&properties);
        std::cout<<"PASS: real Vulkan Earth HD/voxel/crater range truth, georeferenced linear RGB, thermal material, radar CPI gating, total destruction and atomic publication on "<<properties.deviceName<<'\n';
    }catch(...){std::filesystem::remove_all(root);throw;}
    std::filesystem::remove_all(root);return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
