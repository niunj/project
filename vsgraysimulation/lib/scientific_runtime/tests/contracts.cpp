#include <vsgraysim/engine/Science.h>
#include <vsgraysim/engine/Resources.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace vsgraysim::sdk;
namespace {
void check(bool pass){if(!pass)throw std::runtime_error("unexpected scientific result");}
void close(double a,double b){check(std::abs(a-b)<1e-9);}
template<class F> void reject(F f){
    try{f();}catch(const std::exception&){return;}
    throw std::runtime_error("invalid scientific input was accepted");
}
}
int main(int argc,char** argv)try{
    check(argc==2);
    const auto engineering=ScienceMode::Engineering,strict=ScienceMode::Strict;
    const auto nm=WavelengthUnit::Nanometre;
    Science db(argv[1]);
    check(db.catalog().size()==34);
    close(db.constant("c","m/s"),299792458);
    reject([&]{db.constant("c","km/s");});
    close(db.sample("cie.d65",.56,WavelengthUnit::Micrometre,strict),100);
    close(db.sample("cie.y",560e-9,WavelengthUnit::Metre,strict),.995);
    close(db.sample("glass.nbk7",1530,nm,engineering,25),.980);
    close(db.sample("glass.nbk7",1530,nm,engineering,17.5),std::sqrt(.980*.992));
    reject([&]{db.sample("glass.nbk7",1530,nm,engineering);});
    reject([&]{db.sample("glass.nbk7",1530,nm,engineering,9);});
    reject([&]{db.sample("cie.y",900,nm,strict);});
    reject([&]{db.sample("road.concrete",550,nm,strict);});
    reject([&]{db.sample("grass.lawn",409,nm,engineering);});
    reject([&]{db.weightedMean("grass.lawn",{{380,1},{780,1}},engineering);});
    reject([&]{db.weightedMean("road.asphalt",{{1000,1},{3000,1}},engineering);});
    reject([&]{db.weightedMean("road.asphalt",{{400,0},{700,0}},engineering);});
    reject([&]{db.weightedMean("road.asphalt",{{500,1},{500,1}},engineering);});
    reject([&]{db.color("glass.nbk7",engineering);});
    auto mean=db.weightedMean("road.asphalt",{{400,0},{560,1},{700,0}},engineering);
    check(mean>0&&mean<.2);
    close(db.visibleReflectance("road.asphalt",engineering),.0900639739666);
    close(db.color("road.concrete",engineering).linearSrgb[0],.324079689164);
    AirState air;
    InfraredPath path;
    auto ray=[&]{return db.transport(air,path,engineering);};
    auto lwir=ray();
    close(lwir.transmittance,.770272009495);
    check(lwir.pathRadiance>0&&lwir.pathRadiance<lwir.observerBlackbody);
    path.distanceM=0;
    close(ray().transmittance,1);
    close(ray().pathRadiance,0);
    path.distanceM=1000;
    path.observerM=path.endpointM=3000;
    check(ray().transmittance>lwir.transmittance);
    path={};
    air.humidity=.9;
    check(ray().transmittance<lwir.transmittance&&ray().pathRadiance>lwir.pathRadiance);
    for(const auto band: {std::pair{1000.,3000.},std::pair{3000.,5000.},std::pair{8000.,14000.}}){
        air={};path={band.first,band.second,1000,100,100,"camera"};
        const auto clear=ray();
        air.rainMmHour=6;const auto rain=ray();
        air.rainMmHour=35;const auto heavy=ray();
        air.rainMmHour=0;air.snowMmHour=2;const auto snow=ray();
        check(clear.transmittance>rain.transmittance&&rain.transmittance>heavy.transmittance);
        check(clear.transmittance>snow.transmittance&&snow.weatherOpticalDepth>rain.weatherOpticalDepth);
        std::cout<<band.first<<" nm 1 km clear/rain/heavy/snow "
                 <<clear.transmittance<<" "<<rain.transmittance<<" "<<heavy.transmittance<<" "<<snow.transmittance<<'\n';
    }
    path={};air={};air.rainMmHour=30;air.visibilityM=1500;
    check(ray().weatherOpticalDepth>0&&ray().transmittance<lwir.transmittance);
    path.observerM=path.endpointM=3000;
    close(ray().weatherOpticalDepth,0);
    air={};path={3000,5000,1000,0,0,"aqua.20"};
    auto window=ray();
    path.response="aqua.24";
    check(window.transmittance>ray().transmittance+.2);
    path={1000,3000,1000,0,0,"aqua.6"};
    check(ray().transmittance>0&&ray().transmittance<1);
    path={8000,14000,10000,0,8000,"camera"};
    auto up=ray();
    std::swap(path.observerM,path.endpointM);
    close(up.transmittance,ray().transmittance);
    check(up.pathRadiance>ray().pathRadiance);
    reject([&]{db.transport(air,path,strict);});
    path.response="aqua.20";
    reject(ray);
    path={};path.endpointM=1001;
    reject(ray);
    path={};air.humidity=1.1;
    reject(ray);
    air={};path.firstNm=3300;
    reject(ray);
    auto rsr=db.response("aqua.31",engineering);
    check(rsr.size()==45&&db.weightedMean("sand.ottawa.ir",rsr,engineering)>0);
    reject([&]{db.response("cie.x",engineering);});
    for(auto key:{"sand.ottawa.ir","mineral.diaspore.ir","mineral.garnet.ir","mineral.rectorite.ir"}){
        for(bool lw:{false,true}) {
            double eps=db.opaqueEmissivity(key,lw,293.15,engineering);
            check(eps>0&&eps<1);
        }
    }
    reject([&]{db.opaqueEmissivity("sand.ottawa.ir",false,293.15,strict);});
    reject([&]{db.opaqueEmissivity("road.asphalt",true,293.15,engineering);});
    auto before=Resources::shared().stats();
    Science again(argv[1]);
    close(again.visibleReflectance("road.asphalt",engineering),.0900639739666);
    close(again.color("road.concrete",engineering).linearSrgb[0],.324079689164);
    check(Resources::shared().stats().hits==before.hits+2);
    reject([&]{again.visibleReflectance("road.asphalt",strict);});
    Resources::shared().trim(0);
    check(Science(argv[1]).release()==db.release());
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
