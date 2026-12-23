#include "../service/LocalCloudField.h"
#include <QCryptographicHash>
#include <QFile>
#include <QTemporaryDir>
#include <stdexcept>
#include <iostream>
using namespace vsgraysim::service;
int main(){
    QTemporaryDir dir;
    if(!dir.isValid())throw std::runtime_error("cloud test directory");
    CloudTick tick{0,0.,std::nullopt};
    LocalCloudField field(tick,{{"wind_speed",5.},{"wind_az",90.}},dir.path().toStdString(),"session");
    const auto initial=field.publish();
    for(unsigned i=1;i<=10;++i)field.advance({i,i*.02,std::nullopt});
    const auto live=field.publish();
    // The initial published volume already includes its seed step.
    const auto start=initial.at("wind_travel_east_north_m").at(0).get<double>();
    if(initial==live||live.at("field_tick")!="10"||live.at("revision")!="5"||
       live.at("wind_travel_east_north_m").at(0).get<double>()-start!=1.)throw std::runtime_error("headless cloud cadence "+live.dump());
    for(int i=0;i<8;++i){
        field.advance({10,.2,std::nullopt});
        if(field.publish()!=live)throw std::runtime_error("paused cloud changed");
    }
    QFile f(dir.filePath("cloud-session-5.bin"));
    if(!f.open(QIODevice::ReadOnly)||f.size()!=96*64*96*16)throw std::runtime_error("published cloud size");
    const auto hash=QCryptographicHash::hash(f.readAll(),QCryptographicHash::Sha256).toHex().toStdString();
    if(live.at("sha256")!=hash)throw std::runtime_error("cloud publication hash");
    field.advance({13,.26,std::nullopt});
    field.stageDisplay();
    field.advance({15,.30,std::nullopt});
    field.stageDisplay();
    const auto partial=field.publish(true);
    if(std::stoull(partial.at("field_tick").get<std::string>())>13)throw std::runtime_error("in-flight revision replaced");
    const auto final=field.publish();
    if(final.at("field_tick")!="15" || field.publish()!=final)throw std::runtime_error("pause barrier lost last field");
    QFile latest(dir.filePath("cloud-session-7.bin"));
    if(!latest.open(QIODevice::ReadOnly) || QCryptographicHash::hash(latest.readAll(),QCryptographicHash::Sha256).toHex().toStdString()!=final.at("sha256"))
        throw std::runtime_error("asynchronous cloud hash mismatch");
    const auto file=dir.filePath("resume.bin").toStdString();
    field.advance({16,.32,std::nullopt});
    auto saved=field.checkpoint(file);
    LocalCloudField resumed({16,.32,std::nullopt},{{"wind_speed",5.},{"wind_az",90.}},dir.path().toStdString(),"resumed");
    resumed.restore(file,saved,{16,.32,std::nullopt});
    for(unsigned i=17;i<=27;++i){
        field.advance({i,i*.02,std::nullopt});
        resumed.advance({i,i*.02,std::nullopt});
    }
    for(auto key:{"revision","field_tick","wind_travel_east_north_m","sha256"})
        if(field.publish().at(key)!=resumed.publish().at(key))throw std::runtime_error("cloud continuation diverged");
    std::cout<<live.dump()<<"\n";
}
