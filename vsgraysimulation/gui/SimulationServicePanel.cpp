#include "SimulationServicePanel.h"
#include "SimulationWorkerClient.h"

#include <QComboBox>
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
    layout->addRow(openDisplay_);
    layout->addRow(notice_);
    connect(platforms_, &QComboBox::currentIndexChanged, this, [this] { updateStatus(client_.status()); });
    connect(openDisplay_, &QPushButton::clicked, this, [this, endpoint, run] {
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

void SimulationServicePanel::updateStatus(const Json& status) {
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
    openDisplay_->setEnabled(status.value("initialized", false) &&
        status.value("state", std::string{}) != "stopped" && status.value("state", std::string{}) != "fault");
    const auto id = selected(platforms_);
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
        if (platform.contains("yaw") && platform.contains("speed"))
            lines << tr("姿态航向 %1° · 水平速度 %2 m/s").arg(platform.at("yaw").get<double>(),0,'f',1)
                .arg(platform.at("speed").get<double>(),0,'f',2);
        if (platform.contains("latitude") && platform.contains("longitude"))
            lines << tr("纬度 %1° · 经度 %2°").arg(platform.at("latitude").get<double>(),0,'f',6)
                .arg(platform.at("longitude").get<double>(),0,'f',6);
        state_->setText(lines.join('\n'));
        break;
    }
}

}
