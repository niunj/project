#include <vsgraysim/engine/Science.h>
#include <iostream>
#include <iomanip>

using namespace vsgraysim::sdk;
int main(int argc,char** argv) try {
    const auto& db=Science::shared();
    std::cout<<std::setprecision(12)<<"release "<<db.release()<<'\n';
    if(argc==1){
        for(const auto& s:db.catalog())
            std::cout<<s.id<<' '<<s.quantity<<' '<<s.grade<<' '<<s.firstNm<<".."<<s.lastNm<<" nm  "<<s.description<<'\n';
        return 0;
    }
    auto number=[](std::string arg) {
        size_t consumed;
        double x=std::stod(arg,&consumed);
        if(consumed!=arg.size())throw std::invalid_argument("invalid numeric argument");
        return x;
    };
    if(std::string(argv[1])=="--air") {
        if(argc!=10&&argc!=11)throw std::invalid_argument(
            "voxel_science --air first_nm last_nm distance_m observer_m endpoint_m T_K RH_0_1 visibility_m [response]");
        AirState air{number(argv[7]),number(argv[8]),number(argv[9])};
        InfraredPath path{number(argv[2]),number(argv[3]),number(argv[4]),number(argv[5]),number(argv[6]),
                          argc==11?argv[10]:""};
        auto v=db.transport(air,path,ScienceMode::Engineering);
        std::cout<<"engineering transmittance "<<v.transmittance<<" path_emission "<<v.pathRadiance
                 <<" W/m2/sr blackbody "<<v.observerBlackbody<<" W/m2/sr\n";
        return 0;
    }
    const auto s=db.describe(argv[1]);
    std::cout<<s.description<<"\n"<<s.source<<"  "<<s.edition<<"  "<<s.grade
             <<"\nsha256 "<<s.sha256<<"\n"<<s.conditions<<'\n';
    if(argc==3||argc==4) {
        auto value=db.sample(s.id,number(argv[2]),WavelengthUnit::Nanometre,ScienceMode::Preview,
                             argc==4?std::optional<double>(number(argv[3])):std::nullopt);
        std::cout<<s.quantity<<' '<<value<<" ["<<s.unit<<"]\n";
    }else if(argc==2&&s.quantity=="reflectance"&&s.firstNm<=380&&s.lastNm>=780){
        auto c=db.color(s.id,ScienceMode::Preview);
        std::cout<<"TV 380..780 nm flat "<<db.visibleReflectance(s.id,ScienceMode::Preview)
                 <<"\nD65 linear sRGB "<<c.linearSrgb[0]<<' '<<c.linearSrgb[1]<<' '<<c.linearSrgb[2]<<'\n';
    }else if(argc!=2)throw std::invalid_argument("voxel_science [sample [nm [mm]]]");
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
