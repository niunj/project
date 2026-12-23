#pragma once
#include "../SimulationWorkerClient.h"
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace vsgraysim::gui::display {
// A station edits only the capabilities advertised by its current owner.
class StationSettings final : public QPushButton {
    using Json=nlohmann::json;
    SimulationWorkerClient* client_;
    const bool sensor_;
    uint32_t target_=0;
    Json settings_;
    QDialog* open_=nullptr;
    QLabel* readings_=nullptr;
    QString actual() const {
        QStringList values;
        const auto state=settings_.value("actual",Json::object());
        for(const auto& [k,label]:std::initializer_list<std::pair<const char*,const char*>>{
            {"motor_rpm","电机 rpm"},{"left_deg","左舵 °"},{"right_deg","右舵 °"},{"airspeed_mps","空速 m/s"},
            {"speed_mps","速度 m/s"},{"climb_mps","升降率 m/s"},{"steer_deg","前轮转角 °"},
            {"shaft_rpm","轴速 rpm"},{"rudder_deg","实际舵角 °"},{"turn_dps","转率 °/s"},
            {"fov_deg","水平视场 °"},{"integration_ms","积分 ms"},{"pulse_us","脉宽 μs"},{"bandwidth_mhz","带宽 MHz"}})
            if(state.contains(k)){
                auto name=QString::fromUtf8(label);
                if(std::string_view(k)=="integration_ms")
                    for(const auto& field:settings_.at("fields"))if(field.at("key")==k)name=QString::fromStdString(field.at("label"));
                values<<name+"  "+QString::number(state.at(k).get<double>(), 'f',3);
            }
        if(settings_.contains("range_track")){
            const auto& track=settings_.at("range_track");
            values<<tr("回波帧 %1").arg(QString::fromStdString(track.at("frame_id")));
            values<<(track.contains("slant_range_m")?tr("距离 %1 m").arg(track.at("slant_range_m").get<double>(),0,'f',1):tr("无稳定回波"));
        }
        return values.join("   ");
    }
    void edit(){
        if(!target_||open_||client_->commandPending())return;
        const auto id=target_;
        auto* dialog=open_=new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName("settings_dialog");
        dialog->setWindowTitle(text()+"  #"+QString::number(id));
        auto* stack=new QVBoxLayout(dialog);
        auto* form=new QFormLayout;
        stack->addLayout(form);
        std::map<std::string,std::function<Json()>> inputs;
        for(const auto& field:settings_.at("fields")){
            const auto key=field.at("key").get<std::string>();
            const auto label=QString::fromStdString(field.at("label"));
            QWidget* widget;
            if(field.contains("options")){
                auto* box=new QComboBox(dialog);
                for(const auto& [value,name]:field.at("options").items())
                    box->addItem(QString::fromStdString(name),QString::fromStdString(value));
                box->setCurrentIndex(box->findData(QString::fromStdString(field.at("value"))));
                inputs[key]=[box]{return Json(box->currentData().toString().toStdString());};
                widget=box;
            }else{
                auto* box=new QDoubleSpinBox(dialog);
                box->setDecimals(field.at("step").get<double>()<.01?6:2);
                box->setRange(field.at("min"),field.at("max"));
                box->setSingleStep(field.at("step"));
                box->setValue(field.at("value"));
                inputs[key]=[box]{return Json(box->value());};
                widget=box;
            }
            widget->setObjectName("field_"+QString::fromStdString(key));
            widget->setToolTip(QString::fromStdString(key));
            form->addRow(label,widget);
        }
        const auto relevant=[dialog]{
            auto choice=[&](const QString& key){
                auto* box=dialog->findChild<QComboBox*>("field_"+key);
                return box?box->currentData().toString():QString{};
            };
            const auto scan=choice("scan");
            for(auto* edit:dialog->findChildren<QDoubleSpinBox*>()){
                const auto key=edit->objectName().mid(6);
                edit->setDisabled((key=="rpm_cmd"&&choice("telegraph")!="rpm")||
                    (key=="extent_deg"&&scan!="sector")||
                    (key=="period_s"&&scan!="sector"&&scan!="circle")||
                    (key=="sweep_mhz"&&choice("waveform")!="lfm")||
                    ((key=="azimuth_deg"||key=="tilt_deg")&&scan.startsWith("track/")));
            }
        };
        for(auto* box:dialog->findChildren<QComboBox*>())
            connect(box,&QComboBox::currentIndexChanged,dialog,relevant);
        relevant();
        readings_=new QLabel(actual(),dialog);
        readings_->setWordWrap(true);
        stack->addWidget(readings_);
        auto* buttons=new QDialogButtonBox(QDialogButtonBox::Apply|QDialogButtonBox::Cancel,dialog);
        auto* apply=buttons->button(QDialogButtonBox::Apply);
        apply->setText(tr("下达"));apply->setObjectName("settings_apply");
        stack->addWidget(buttons);
        connect(apply,&QPushButton::clicked,dialog,[this,id,inputs,dialog]{
            if(id!=target_||client_->commandPending()||!isEnabled()||!isVisible())return;
            auto args=Json::object();
            for(const auto& [key,value]:inputs){
                const auto* widget=dialog->findChild<QWidget*>("field_"+QString::fromStdString(key));
                if(widget&&widget->isEnabled())args[key]=value();
            }
            client_->sendStationSettings(sensor_,id,args);
            dialog->accept();
        });
        connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::reject);
        connect(dialog,&QDialog::finished,this,[this]{open_=nullptr;readings_=nullptr;});
        dialog->open();
    }
public:
    StationSettings(QWidget* parent,SimulationWorkerClient* client,bool sensor)
        :QPushButton(parent),client_(client),sensor_(sensor){
        setObjectName(sensor?"receiver_settings":"drive_settings");
        hide();
        connect(this,&QPushButton::clicked,this,[this]{edit();});
    }
    void bind(uint32_t id,const Json& owner){
        if(!owner.contains("station"))id=0;
        if(id!=target_&&open_)open_->reject();
        target_=id;
        setVisible(id!=0);
        if(!id)return;
        settings_=owner.at("station");
        const auto type=settings_.value("type","");
        setText(type=="car"?tr("车辆驾驶"):type=="rotor"?tr("直升机驾驶"):type=="wing"?tr("手动飞控"):type=="bridge"?tr("驾驶台"):type=="radar"?tr("扫描与波形"):tr("云台与镜头"));
        const auto telemetry=actual();
        setToolTip(telemetry);
        if(readings_)readings_->setText(telemetry);
    }
};
}
