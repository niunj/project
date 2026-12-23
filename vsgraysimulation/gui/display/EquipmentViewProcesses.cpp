#include <vsgraysim/process/Process.h>
#include <QDebug>
#include "EquipmentViewProcesses.h"
#include <vsgraysim/model_packages/SceneModelRegistry.h>
#include <QCoreApplication>
#include <QFileInfo>
#include <QUuid>
#include <QFile>
#include <fstream>
namespace vsgraysim::gui::display {
namespace {
bool launch(process::Child& child,const QStringList& args,process::Resources cost){
    process::Launch spec;
    spec.executable=QCoreApplication::applicationFilePath().toStdString();
    spec.cost=cost;
    for(const auto& arg:args)spec.arguments.push_back(arg.toStdString());
    try {child.start(spec);return true;}
    catch(const std::exception& e){qWarning()<<"Display worker:"<<e.what();return false;}
}
}
EquipmentViewProcesses::~EquipmentViewProcesses(){
    closeAll();
    for(auto& [key,p]:consoles_)p->stop();
    for(auto& [id,v]:views_)v.process->stop();
}
bool EquipmentViewProcesses::open(const EquipmentInfo& equipment,const std::string& scene){
    if(!directory_.isValid()||scene.empty())return false;
    auto it=views_.find(equipment.equipment_id);
    if(it!=views_.end()&&it->second.process->running()){
        if(it->second.scene!=scene||it->second.equipment.platform_id!=equipment.platform_id){
            close(equipment.equipment_id);
            return false;
        }
        it->second.process->send("raise\n");
        return true;
    }
    if(it==views_.end()&&views_.size()>=24)return false;
    auto& view=views_[equipment.equipment_id];if(!view.path.isEmpty())QFile::remove(view.path);
    view.process=std::make_shared<process::Child>();view.equipment=equipment;view.scene=scene;view.report=nlohmann::json::object();
    view.path=directory_.path()+"/"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".json";
    QString mode=equipment.type==SensorType::RADAR?"radar":equipment.type==SensorType::IR?"infrared":equipment.type==SensorType::SAR?"sar":equipment.type==SensorType::SONAR?"sonar":"optical";
    if(const auto* model=model_packages::equipmentModel(equipment.model_id))
        mode=QString::fromLatin1(model->console.data(),qsizetype(model->console.size()));
    QStringList args{"--equipment-view="+QString::number(equipment.equipment_id),"--workmode="+mode,"--view-state="+view.path,"--view-scene="+QString::fromStdString(scene),"--view-managed=1"};
    const auto* app=QCoreApplication::instance();
    const auto run=app->property("displayServiceRun").toString();
    if(!run.isEmpty())args<<"--service-run="+run<<"--service-url="+app->property("displayServiceUrl").toString();
#ifdef VSGRAYSIM_FORMAL_VALIDATION
    if(qEnvironmentVariableIsSet("VSGRAYSIM_WORKER_PROBE")&&app->arguments().contains("--test-platform-controls=1"))
        args<<"--test-equipment-controls=1";
#endif
    return launch(*view.process,args,{0,128,0});
}
void EquipmentViewProcesses::close(uint32_t id,bool force){auto it=views_.find(id);if(it==views_.end())return;if(force)it->second.process->kill();else {it->second.process->send("quit\n");it->second.process->closeInput();}}
bool EquipmentViewProcesses::openConsole(const QString& mode,uint32_t platform,const std::vector<EquipmentInfo>& equipment,const std::string& scene){
    if(!QStringList{"aircraft","helicopter","airliner","uav"}.contains(mode)||scene.empty())return false;
    const auto key=mode+"_"+QString::number(platform);
    if(!consoles_.count(key)&&consoles_.size()>=16)return false;
    auto& p=consoles_[key];
    if(p&&p->running())return p->send("raise\n");
    p=std::make_shared<process::Child>();
    QStringList ids;for(const auto& e:equipment)if(!platform||e.platform_id==platform)ids<<QString::number(e.equipment_id);
    QStringList args{"--console-view="+mode,"--workmode="+mode,"--equipment="+ids.join(","),"--preferred-platform="+QString::number(platform),"--view-scene="+QString::fromStdString(scene),"--view-managed=1"};
    const auto* app=QCoreApplication::instance();
    const auto run=app->property("displayServiceRun").toString();
    if(!run.isEmpty())args<<"--service-run="+run<<"--service-url="+app->property("displayServiceUrl").toString();
    return launch(*p,args,{0,384,256});
}
void EquipmentViewProcesses::closeConsoles(){for(auto& [key,p]:consoles_)if(p->running()){p->send("quit\n");p->closeInput();}}
void EquipmentViewProcesses::closeAll(){closeConsoles();for(const auto& [id,v]:views_)close(id);}
void EquipmentViewProcesses::poll(){
    for(auto& [key,p]:consoles_)p->running();
    for(auto& [id,v]:views_){v.process->running();QFileInfo file(v.path);if(file.exists()&&file.size()<512*1024)try{std::ifstream input(v.path.toStdString());auto report=nlohmann::json::parse(input);if(report.value("equipment_view",uint32_t(0))==id&&report.value("expected_scene",std::string())==v.scene)v.report=std::move(report);}catch(const std::exception&){} }}
nlohmann::json EquipmentViewProcesses::status() const {auto out=nlohmann::json::array();for(const auto& [id,v]:views_){auto row=v.report;row["id"]=id;row["pid"]=v.process->pid();row["process_state"]=(v.process->running()?2:0);row["exit_code"]=(v.process->pid()?0:v.process->exitCode());row["state_file"]=v.path.toStdString();out.push_back(row);}return out;}
nlohmann::json EquipmentViewProcesses::consoleStatus() const {auto out=nlohmann::json::array();for(const auto& [key,p]:consoles_)out.push_back({{"key",key.toStdString()},{"pid",p->pid()},{"process_state",(p->running()?2:0)},{"exit_code",(p->pid()?0:p->exitCode())}});return out;}
}
