#include "SimulationServicePanel.h"
#include "SimulationWorkerClient.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QUrlQuery>
#include <QInputDialog>
#include <QPlainTextEdit>
#include <QMessageBox>
#include <QHBoxLayout>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QCoreApplication>
#include "base/DesktopApplication.h"
#include <QUrl>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>

namespace vsgraysim::gui {
namespace {
using Json = nlohmann::json;
uint32_t selected(const QComboBox* box) { return box->currentData().toUInt(); }

void populate(QComboBox* box, const Json& items, const char* key, const QString& placeholder) {
    const auto previous = selected(box);
    bool same = box->count() == int(items.size()) + 1;
    int index = 1;
    for (const auto& row : items) {
        const auto id = row.at(key).get<uint32_t>();
        if (!same || box->itemData(index).toUInt() != id) same = false;
        ++index;
    }
    if (same) return;
    const QSignalBlocker blocker(box);
    box->clear();
    box->addItem(placeholder, 0);
    for (const auto& row : items)
        box->addItem(QString::fromStdString(row.at("name").get<std::string>()), row.at(key).get<uint32_t>());
    box->setCurrentIndex(std::max(0, box->findData(previous)));
}
}

SimulationServicePanel::SimulationServicePanel(SimulationWorkerClient& client, const QUrl& endpoint,
                                               const QString& run, QWidget* parent)
    : QWidget(parent), client_(client) {
    auto* layout = new QFormLayout(this);
    platforms_ = new QComboBox(this);
    platforms_->setObjectName("servicePlatforms");
    heading_ = new QDoubleSpinBox(this);
    heading_->setObjectName("serviceHeading");
    heading_->setRange(0, 359.99);
    speed_ = new QDoubleSpinBox(this);
    speed_->setObjectName("serviceSpeed");
    state_ = new QLabel(this);
    state_->setObjectName("servicePlatformState");
    state_->setWordWrap(true);
    equipmentStatus_ = new QLabel(this);
    equipmentStatus_->setTextFormat(Qt::PlainText);
    equipmentStatus_->setWordWrap(true);
    openDisplay_ = new QPushButton(tr("打开本会话 Qt 显控"), this);
    openDisplay_->setObjectName("serviceOpenDisplay");
    openDisplay_->setEnabled(false);
    notice_ = new QLabel(this);
    notice_->setObjectName("serviceCommandNotice");
    notice_->setWordWrap(true);
    apply_ = new QPushButton(tr("提交航向与航速"), this);
    apply_->setObjectName("serviceSendCourse");
    apply_->setEnabled(false);
    layout->addRow(tr("平台"), platforms_);
    layout->addRow(state_);
    focus_=new QPushButton(tr("定位平台"),this);
    follow_=new QPushButton(tr("跟随平台"),this);
    follow_->setCheckable(true);
    layout->addRow(focus_,follow_);
    connect(focus_,&QPushButton::clicked,this,[this]{focusPlatform();});
    connect(follow_,&QPushButton::toggled,this,[this](bool active){if(active)focusPlatform();});
    cloudStatus_=new QLabel(this);
    cloudStatus_->setObjectName("serviceLocalCloud");
    layout->addRow(cloudStatus_);
    layout->addRow(tr("航向 (°)"), heading_);
    layout->addRow(tr("航速 (m/s)"), speed_);
    layout->addRow(apply_);
    layout->addRow(tr("在线装备"), equipmentStatus_);
    radioModes_=new QComboBox(this);
    radioModes_->setObjectName("radioValidationMode");
    radioLabel_=new QLabel(tr("传播校验"),this);
    layout->addRow(radioLabel_,radioModes_);
    radioModes_->hide();radioLabel_->hide();
    auto* manager=new QPushButton(tr("任务管理中心"),this);
    const auto browser=[this,endpoint,run](const QString& path){
        auto url=endpoint.resolved(QUrl(path));
        QUrlQuery query;
        query.addQueryItem("run",run);
        query.addQueryItem("node",QString::fromStdString(client_.status().at("resource_summary").value("node","local")));
        url.setQuery(query);
        QDesktopServices::openUrl(url);
    };
    connect(manager,&QPushButton::clicked,this,[this,run,browser]{
        if(client_.director()){browser("/manager");return;}
        const auto exe=QCoreApplication::applicationDirPath()+"/vsgraysim_task_manager";
        if(!::vsgraysim::ui::openDesktopApplication(exe,{"--run",run}))
            notice_->setText(tr("无法启动任务管理中心"));
    });
    manager->setObjectName("directorManager");
    layout->addRow(openDisplay_,manager);
    events_=new QPlainTextEdit(this);
    events_->setObjectName("serviceEvents");
    events_->setReadOnly(true);
    events_->setMaximumHeight(124);
    auto* mark=new QPushButton(tr("事件备注"),this);
    seat_=new QPushButton(tr("协作席位"),this);
    archive_=new QPushButton(tr("归档实验"),this);
    auto* actions=new QHBoxLayout;
    for(auto* b:{mark,seat_,archive_})actions->addWidget(b);
    layout->addRow(actions);
    layout->addRow(events_);
    layout->addRow(notice_);
    connect(mark,&QPushButton::clicked,this,[this]{
        const auto text=QInputDialog::getText(this,tr("事件备注"),tr("在收到备注的仿真步记录")).trimmed();
        if(!text.isEmpty())client_.postOperatorAction("events",{{"text",text.toStdString()}});
    });
    connect(archive_,&QPushButton::clicked,this,[this]{
        const auto title=QInputDialog::getText(this,tr("归档实验"),tr("实验名称")).trimmed();
        if(!title.isEmpty())client_.postOperatorAction("archives",{{"name",title.toStdString()}});
    });
    connect(seat_,&QPushButton::clicked,this,[this]{
        const auto access=client_.status().at("access");
        QStringList names;
        for(const auto& item:access.at("members").items())
            names<<QString::fromStdString(item.key());
        const auto who=QInputDialog::getItem(this,tr("协作席位"),tr("输入账号或选择已有成员"),names,0,true).trimmed();
        if(who.isEmpty())return;
        const auto platform=selected(platforms_);
        QStringList choices{tr("观察席（收回操纵权）"),tr("移出实例")};
        if(platform&&std::find(access.at("available").begin(),access.at("available").end(),std::to_string(platform))!=access.at("available").end())
            choices<<tr("交接当前平台 #%1 操纵权").arg(platform);
        bool ok=false;
        const auto selectedRole=QInputDialog::getItem(this,tr("更新授权"),who,choices,0,false,&ok);
        if(ok)client_.postOperatorAction("seats",{{"account",who.toStdString()},{"expected_revision",access.at("revision")},
            {"platform_id",selectedRole==choices[1]?Json(nullptr):Json(selectedRole==choices[0]?0u:platform)}});
    });
    connect(platforms_, &QComboBox::currentIndexChanged, this, [this] { updateStatus(client_.status()); });
    connect(openDisplay_, &QPushButton::clicked, this, [this, endpoint, run,browser] {
        if(client_.director()){browser("/display");return;}
        const auto executable = QCoreApplication::applicationDirPath() + "/vsgraysim_control";
        if (!::vsgraysim::ui::openDesktopApplication(executable, {"--service-run=" + run, "--service-url=" + endpoint.toString()}))
            notice_->setText(tr("无法启动 Qt 显控，请检查应用部署目录。"));
    });
    connect(apply_, &QPushButton::clicked, this, [this] {
        client_.setCourse(selected(platforms_), heading_->value(), speed_->value());
    });
    connect(radioModes_,qOverload<int>(&QComboBox::activated),this,[this](int index) {
        client_.setRadioValidationMode(radioModes_->itemData(index).toString());
    });
    client_.serviceNotice = [this](const auto& notice) { notice_->setText(notice); };
}

void SimulationServicePanel::focusPlatform(){
    const auto& s=client_.status();
    if(!locate||!s.contains("platforms"))return;
    for(const auto& p:s.at("platforms"))if(p.at("platform_id")==selected(platforms_)&&p.contains("position")){
        const auto& v=p.at("position");
        if(v.is_array()&&v.size()==3)locate(v.at(0).get<double>(),v.at(1).get<double>(),v.at(2).get<double>());
        return;
    }
}

void SimulationServicePanel::updateStatus(const Json& status) {
    const bool host=status.value("access",Json::object()).value("role","")=="owner";
    if(client_.director()){
        auto* form=static_cast<QFormLayout*>(layout());
        for(auto* field:{heading_,speed_})form->setRowVisible(field,false);
        apply_->hide();
        openDisplay_->setText(tr("打开显控"));
        findChild<QPushButton*>("directorManager")->setEnabled(host&&status.contains("resource_summary"));
        seat_->setVisible(host);archive_->setVisible(host);
    }
    archive_->setEnabled(status.value("state","")=="paused"||status.value("state","")=="stopped");
    seat_->setEnabled(host&&(client_.director()||!status.value("account","").empty()));
    QStringList lines;
    const auto history=status.value("events",Json::array());
    for(auto it=history.rbegin();it!=history.rend();++it){
        auto action=QString::fromStdString(it->value("text",""));
        const auto kind=it->value("kind","");
        if(kind=="state"||kind=="command"||kind=="failed"){
            static const QMap<QString,QString> names{{"play","运行"},{"pause","暂停"},{"step","单步"},{"checkpoint","保存检查点"},
                {"running","运行中"},{"paused","已暂停"},{"initialize","完成初始化"},{"stop","停止"},{"recover","恢复"}};
            if(action.startsWith("set_weather ")){
                const auto args=Json::parse(action.mid(12).toStdString(),nullptr,false);
                action=tr("调整世界环境");
                if(args.is_object()){
                    if(auto* list=window()->findChild<QComboBox*>("weatherPreset");list&&args.contains("preset"))
                        action+=" · "+list->itemText(list->findData(QString::fromStdString(args.at("preset").get<std::string>())));
                    if(args.contains("temperature_c"))action+=tr(" · %1 °C").arg(args.at("temperature_c").get<double>());
                    if(args.value("duration_s",0.)>0)action+=tr(" · 过渡 %1 s").arg(args.at("duration_s").get<double>());
                }
            }else action=names.value(action,action);
            if(kind=="failed")action=tr("失败 · ")+action;
        }
        lines<<QString("#%1  %2  %3").arg(QString::fromStdString(it->value("tick","")),
            QString::fromStdString(it->value("actor","")),action);
    }
    const auto text=lines.join('\n');
    if(text!=events_->toPlainText())events_->setPlainText(text);
    const auto radio=status.value("radio_validation",Json());
    radioModes_->setVisible(radio.is_object());radioLabel_->setVisible(radio.is_object());
    if (radio.is_object()) {
        const QSignalBlocker blocker(radioModes_);
        const auto& options=radio.at("options");
        if (radioModes_->count()!=int(options.size())) {
            radioModes_->clear();
            for (const auto& option:options) radioModes_->addItem(
                QString::fromStdString(option.at("label").get<std::string>()),QString::fromStdString(option.at("id").get<std::string>()));
        }
        radioModes_->setCurrentIndex(radioModes_->findData(QString::fromStdString(radio.at("mode").get<std::string>())));
    }
    const auto cloud=status.find("local_cloud");
    cloudStatus_->setVisible(cloud!=status.end());
    if(cloud!=status.end()) cloudStatus_->setText(tr("局部云场 v%1 · 场步 %2 · 中心液水 %3 g/m³")
        .arg(QString::fromStdString(cloud->at("revision").get<std::string>()),
             QString::fromStdString(cloud->at("field_tick").get<std::string>()))
        .arg(cloud->at("centre_liquid_kg_m3").get<double>()*1000.,0,'g',4));
    const auto platforms = status.value("platforms", Json::array());
    populate(platforms_, platforms, "platform_id", tr("选择平台"));
    const auto units = status.value("equipment", Json::array());
    const auto powered = std::count_if(units.begin(), units.end(), [](const auto& unit) {
        return unit.value("powered", false);
    });
    equipmentStatus_->setText(tr("%1 台 · %2 台通电").arg(units.size()).arg(powered));
    openDisplay_->setEnabled((!client_.director()||status.contains("resource_summary"))&&status.value("initialized", false) &&
        status.value("state", std::string{}) != "stopped" && status.value("state", std::string{}) != "fault");
    const auto id = selected(platforms_);
    focus_->setEnabled(id!=0);follow_->setEnabled(id!=0);
    if(follow_->isChecked())focusPlatform();
    const auto controls = status.value("prescribed_controls", Json::object());
    const auto command = controls.find(std::to_string(id));
    const bool allowed = status.value("initialized", false) && command != controls.end();
    apply_->setEnabled(allowed);
    heading_->setEnabled(allowed);
    speed_->setEnabled(allowed);
    if (allowed) speed_->setMaximum(command->at("max_speed_mps").get<double>());
    state_->clear();
    for (const auto& platform : platforms) if (platform.at("platform_id") == id) {
        QStringList lines;
        const auto angle=[](double v){return std::fmod(std::round(v*10.)/10.+360.,360.);};
        if(platform.contains("heading_deg"))
            lines << tr("真北航向 %1°").arg(angle(platform.at("heading_deg").get<double>()),0,'f',1);
        else if(platform.contains("yaw"))
            lines << tr("局部偏航 %1°").arg(angle(platform.at("yaw").get<double>()),0,'f',1);
        if(platform.contains("course_deg"))
            lines << tr("航迹角 %1°").arg(angle(platform.at("course_deg").get<double>()),0,'f',1);
        if(platform.contains("speed"))
            lines << tr("水平速度 %1 m/s").arg(platform.at("speed").get<double>(),0,'f',2);
        const auto route=platform.value("route_state",std::string{});
        if(route=="loiter")lines << tr("盘旋");
        if(route=="hold")lines << tr("已到达");
        if (platform.contains("latitude") && platform.contains("longitude"))
            lines << tr("纬度 %1° · 经度 %2°").arg(platform.at("latitude").get<double>(),0,'f',6)
                .arg(platform.at("longitude").get<double>(),0,'f',6);
        state_->setText(lines.join('\n'));
        break;
    }
}

}
