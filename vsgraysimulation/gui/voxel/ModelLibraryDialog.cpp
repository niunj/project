#include "../ServiceSession.h"
#include "ModelLibraryDialog.h"

#include <vsgraysim/model_sdk/ModelExperiment.h>

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QIntValidator>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QSplitter>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <tuple>
#include <optional>
#include <string_view>
#include <utility>

namespace vsgraysim::gui {
namespace {
constexpr qint64 sweepDurationMs=12000;
constexpr size_t assignmentLimit=1024;

QString text(const nlohmann::json& data,const char* key) {
    return QString::fromStdString(data.at(key).get<std::string>());
}
using Json=nlohmann::json;
struct SensorField {
    const char* key;
    const char* label;
    double low, high;
};
constexpr std::array<SensorField,11> sensorFields{{
    {"temperature_k","参考温度 (K)",1.,5000.},
    {"rho_tv","可见光反射率",0.,1.},
    {"rho_swir","短波红外反射率",0.,1.},
    {"eps_mwir","中波红外发射率",0.,1.},
    {"eps_lwir","长波红外发射率",0.,1.},
    {"rcs_scale","RCS 功率倍率",0.,1e8},
    {"dielectric_model","介电模型 (0–3)",0.,3.},
    {"dielectric_real","介电常数实部",1.,1e8},
    {"dielectric_imag","介电损耗项",0.,1e8},
    {"sigma0_db","散射系数 σ⁰ (dB)",-120.,120.},
    {"surface_rough","归一化粗糙度",0.,1.}
}};

std::vector<QLineEdit*> addSensorFields(QFormLayout* form,const Json& values=Json::object()) {
    std::vector<QLineEdit*> fields;
    for (const auto& specification : sensorFields) {
        auto* field=new QLineEdit;
        field->setObjectName(QString::fromLatin1(specification.key));
        if (std::string_view(specification.key)=="dielectric_model") {
            auto* validator=new QIntValidator(0,3,field);
            validator->setLocale(QLocale::c());
            field->setValidator(validator);
            field->setToolTip(QObject::tr("0 固定、1 海水、2 理想导体、3 频率缩放"));
        } else {
            auto* validator=new QDoubleValidator(specification.low,specification.high,10,field);
            validator->setLocale(QLocale::c());
            field->setValidator(validator);
        }
        field->setPlaceholderText(QObject::tr("沿用材质"));
        if (values.contains(specification.key))
            field->setText(QString::number(values.at(specification.key).get<double>(), 'g',11));
        form->addRow(QObject::tr(specification.label),field);
        fields.push_back(field);
    }
    return fields;
}

std::optional<Json> readProperties(const std::vector<QLineEdit*>& fields) {
    Json result=Json::object();
    for (size_t i=0;i<fields.size();++i) {
        const auto value=fields[i]->text().trimmed();
        if (value.isEmpty()) continue;
        if (!fields[i]->hasAcceptableInput()) return {};
        const auto* key=sensorFields[i].key;
        if (std::string_view(key)=="dielectric_model") result[key]=value.toInt();
        else result[key]=QLocale::c().toDouble(value);
    }
    return result;
}

std::optional<Json> regionEditor(QWidget* parent,const Json& initial) {
    QDialog editor(parent);
    editor.setWindowTitle(QObject::tr("局部体素材质"));
    editor.resize(500,650);
    auto* layout=new QVBoxLayout(&editor);
    auto* scroll=new QScrollArea;
    scroll->setWidgetResizable(true);
    auto* content=new QWidget;
    auto* form=new QFormLayout(content);
    scroll->setWidget(content);
    layout->addWidget(scroll);
    auto* name=new QLineEdit(text(initial,"name"));
    name->setMaxLength(64);
    form->addRow(QObject::tr("区域名称"),name);
    const bool single=initial.contains("cell");
    auto* hint=new QLabel(single ? QObject::tr("单体素 XYZ 索引 %1").arg(QString::fromStdString(initial.at("cell").dump()))
        : QObject::tr("使用局部坐标（米）。区域按体素中心取值，重叠时应用列表中靠后的设置。"));
    hint->setWordWrap(true);
    form->addRow(hint);
    std::array<QDoubleSpinBox*,3> low, high;
    for (size_t axis=0;!single && axis<3;++axis) {
        auto* row=new QHBoxLayout;
        for (const auto& [field,key] : std::array{std::pair{&low[axis],"min_m"},std::pair{&high[axis],"max_m"}}) {
            *field=new QDoubleSpinBox;
            (*field)->setRange(-100000.,100000.);
            (*field)->setDecimals(4);
            (*field)->setValue(initial.at(key).at(axis).get<double>());
            row->addWidget(*field);
        }
        form->addRow(QObject::tr("%1 最小 / 最大").arg(QChar("XYZ"[axis])),row);
    }
    const auto fields=addSensorFields(form,initial.at("properties"));
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    std::optional<Json> result;
    QObject::connect(buttons,&QDialogButtonBox::rejected,&editor,&QDialog::reject);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&editor,[&]{
        const auto values=readProperties(fields);
        if (!values || values->empty() || name->text().trimmed().isEmpty()) {
            QMessageBox::warning(&editor,QObject::tr("局部设置无效"),QObject::tr("填写区域名称和至少一个有效材质参数。"));
            return;
        }
        if (single) {
            result=Json{{"name",name->text().trimmed().toStdString()},{"cell",initial.at("cell")},{"properties",*values}};
            editor.accept();
            return;
        }
        Json minimum=Json::array(), maximum=Json::array();
        for (size_t axis=0;axis<3;++axis) {
            if (low[axis]->value()>=high[axis]->value()) {
                QMessageBox::warning(&editor,QObject::tr("局部设置无效"),QObject::tr("各坐标轴的最小值都须小于最大值。"));
                return;
            }
            minimum.push_back(low[axis]->value());
            maximum.push_back(high[axis]->value());
        }
        result=Json{{"name",name->text().trimmed().toStdString()},{"min_m",minimum},{"max_m",maximum},{"properties",*values}};
        editor.accept();
    });
    editor.exec();
    return result;
}
}

ModelLibraryDialog::ModelLibraryDialog(QWidget* parent,const QUrl& endpoint,const QString& model) : QDialog(parent),
    endpoint_(endpoint.isEmpty()?QUrl(qEnvironmentVariable("VSGRAYSIM_SERVICE_URL","http://127.0.0.1:8765"),
                                     QUrl::StrictMode):endpoint) {
    setWindowTitle(tr("模型工作台 · 模型特征实验室"));
    resize(1370,860);
    setMinimumSize(780,545);
    setStyleSheet("QDialog{background:#101e2a;color:#e9f3f4}"
                  "QScrollArea#modelOptionsScroll,QWidget#modelOptions{background:#101e2a}"
                  "QLabel,QLineEdit,QComboBox,QDoubleSpinBox{color:#e5f2f4}"
                  "QComboBox,QLineEdit,QDoubleSpinBox,QPushButton{background:#213947;"
                  "border:1px solid #35515d;border-radius:6px;padding:6px;color:#edf7f7;min-height:20px}"
                  "QPushButton:disabled{color:#7c939d} QPushButton:hover{border-color:#a1e8d8}");
    auto* layout = new QHBoxLayout(this);
    auto* split=new QSplitter(Qt::Horizontal,this);
    split->setChildrenCollapsible(false);
    layout->addWidget(split);
    auto* visualPanel=new QWidget;
    visualPanel->setMinimumWidth(340);
    auto* previewPanel=new QVBoxLayout(visualPanel);
    previewPanel->setContentsMargins(0,0,0,0);
    auto* studioHeader=new QHBoxLayout;
    library_=new QComboBox;
    library_->setObjectName("libraryCategory");
    library_->addItem(tr("模型库"),false);
    library_->addItem(tr("地形库"),true);
    studioHeader->addWidget(library_);
    models_=new QComboBox;
    models_->setObjectName("libraryModels");
    studioHeader->addWidget(models_,1);
    representation_=new QComboBox;
    representation_->setObjectName("libraryRepresentation");
    studioHeader->addWidget(representation_);
    pickButton_=new QPushButton(tr("拾取体素"));
    pickButton_->setObjectName("libraryPickCell");
    pickButton_->setCheckable(true);
    pickButton_->setEnabled(false);
    studioHeader->addWidget(pickButton_);
    sweepButton_=new QPushButton(tr("自动扫一圈"));
    sweepButton_->setObjectName("librarySweep");
    sweepButton_->setToolTip(tr("从当前方位绕目标扫描 360°，保持仰角和视距，约 12 秒"));
    sweepButton_->setEnabled(false);
    studioHeader->addWidget(sweepButton_);
    sweepStatus_=new QLabel;
    sweepStatus_->setObjectName("librarySweepStatus");
    sweepStatus_->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    studioHeader->addWidget(sweepStatus_);
    previewPanel->addLayout(studioHeader);
    const auto previewLabel=[](const QString& name,const QString& placeholder) {
        auto* image=new QLabel(placeholder);
        image->setObjectName(name);
        image->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
        image->setAlignment(Qt::AlignCenter);
        image->setStyleSheet("background:#111b25;border:1px solid #263647;border-radius:5px");
        return image;
    };
    visual_.image=previewLabel("libraryModelImage",tr("正在连接模型服务"));
    visual_.image->setStyleSheet("background:#2c3640;border:1px solid #263647;border-radius:5px");
    visual_.image->installEventFilter(this);
    visual_.image->setCursor(Qt::OpenHandCursor);
    previewPanel->addWidget(visual_.image,1);
    split->addWidget(visualPanel);

    auto* right=new QSplitter(Qt::Vertical);
    right->setMinimumWidth(395);
    right->setChildrenCollapsible(false);
    split->addWidget(right);
    split->setSizes({730,620});
    auto* side=new QWidget;
    auto* sideLayout=new QVBoxLayout(side);
    sideLayout->setContentsMargins(0,0,0,0);
    auto* experiments=new QHBoxLayout;
    experiments->addWidget(new QLabel(tr("特征实验")));
    experiment_=new QComboBox;
    experiment_->setObjectName("libraryExperimentMode");
    experiment_->addItem(tr("电磁特征"),"electromagnetic");
    experiment_->addItem(tr("动力学"),"dynamics");
    experiment_->addItem(tr("光学特征"),"optical");
    experiment_->addItem(tr("红外特征"),"infrared");
    experiments->addWidget(experiment_,1);
    sideLayout->addLayout(experiments);
    experimentHint_=new QLabel;
    experimentHint_->setWordWrap(true);
    sideLayout->addWidget(experimentHint_);
    auto* scroll = new QScrollArea(side);
    scroll->setObjectName("modelOptionsScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* options = new QWidget;
    options->setObjectName("modelOptions");
    scroll->setWidget(options);
    auto* form = new QFormLayout(options);
    details_ = new QLabel(options);
    details_->setWordWrap(true);
    details_->setTextFormat(Qt::PlainText);
    label_ = new QLineEdit(options);
    label_->setObjectName("libraryName");
    label_->setMaxLength(64);
    form->addRow(details_);
    form->addRow(tr("名称"), label_);
    auto* orientation=new QHBoxLayout;
    orientation->setContentsMargins(0,0,0,0);
    const std::array<QString,3> names{tr("俯仰"),tr("航向"),tr("横滚")};
    for (size_t i=0; i<angles_.size(); ++i) {
        auto* angle = new QDoubleSpinBox(options);
        angle->setRange(-180,180);
        angle->setDecimals(2);
        angle->setSuffix("°");
        angles_[i] = angle;
        if (i == 1) angle->setObjectName("libraryYaw");
        auto* axisLabel=new QLabel(names[i]);
        axisLabel->setBuddy(angle);
        orientation->addWidget(axisLabel);
        orientation->addWidget(angle,1);
    }
    form->addRow(tr("模型姿态"),orientation);
    chamber_=new QCheckBox(tr("显示吸波暗室"));
    chamber_->setObjectName("libraryChamber");
    chamber_->setChecked(true);
    form->addRow(chamber_);
    const auto control=[](double minimum,double maximum,double value,const QString& unit) {
        auto* input=new QDoubleSpinBox;
        input->setRange(minimum,maximum);
        input->setValue(value);
        input->setDecimals(1);
        input->setSuffix(unit);
        input->setKeyboardTracking(false);
        return input;
    };
    flowControls_=new QWidget;
    auto* flow=new QFormLayout(flowControls_);
    flow->setContentsMargins(0,0,0,0);
    windAzimuth_=control(0.,360.,90.,"°");
    windAzimuth_->setObjectName("libraryWindDirection");
    windSpeed_=control(0.,80.,18.," m/s");
    windSpeed_->setObjectName("libraryWindSpeed");
    jet_=new QCheckBox(tr("显示下游喷气"));
    jet_->setObjectName("libraryFlowJet");
    jet_->setChecked(true);
    flow->addRow(tr("来流方向"),windAzimuth_);
    flow->addRow(tr("来流速度"),windSpeed_);
    flow->addRow(jet_);
    form->addRow(flowControls_);
    lampControls_=new QWidget;
    auto* lamps=new QFormLayout(lampControls_);
    lamps->setContentsMargins(0,0,0,0);
    auto* lampLegend=new QLabel(tr("灯位角度为方位 / 仰角。辐照度用于右侧 TV 测量。"));
    lampLegend->setWordWrap(true);
    lamps->addRow(lampLegend);
    for (size_t i=0;i<lamps_.size();++i) {
        const auto& defaults=model_sdk::studioLamps.at(i);
        auto& lamp=lamps_[i];
        lamp.enabled=new QCheckBox(tr("灯 %1").arg(i+1));
        lamp.enabled->setChecked(true);
        lamp.azimuth=control(0.,360.,defaults.azimuthDeg,"°");
        lamp.elevation=control(-85.,85.,defaults.elevationDeg,"°");
        lamp.irradiance=control(0.,1500.,defaults.irradiance," W/m²");
        auto* row=new QHBoxLayout;
        for (auto* input : {lamp.azimuth,lamp.elevation,lamp.irradiance}) row->addWidget(input);
        lamps->addRow(lamp.enabled,row);
    }
    form->addRow(lampControls_);
    materials_=addSensorFields(form);
    regionsButton_=new QPushButton(tr("编辑局部区域（0）"));
    regionsButton_->setObjectName("librarySensorRegions");
    regionsButton_->setEnabled(false);
    form->addRow(regionsButton_);
    sideLayout->addWidget(scroll,1);
    auto* actions=new QHBoxLayout;
    saveButton_ = new QPushButton(tr("保存档案"),side);
    saveButton_->setObjectName("librarySave");
    saveButton_->setEnabled(false);
    importButton_ = new QPushButton(tr("导入 GLB"),side);
    importButton_->setEnabled(false);
    actions->addWidget(importButton_);
    actions->addWidget(saveButton_,1);
    sideLayout->addLayout(actions);
    auto* cameras = new QHBoxLayout;
    for (const auto& [caption,turn,tilt,scale] : std::array<std::tuple<QString,double,double,double>,6>{
        std::tuple{tr("↶"),-20.,0.,1.}, {tr("↷"),20.,0.,1.}, {tr("↑"),0.,10.,1.},
        {tr("↓"),0.,-10.,1.}, {tr("−"),0.,0.,1.25}, {tr("＋"),0.,0.,.8}}) {
        auto* button = new QPushButton(caption,this);
        cameras->addWidget(button);
        connect(button,&QPushButton::clicked,this,[this,turn,tilt,scale]{
            stopSweep();
            yaw_=std::remainder(yaw_+turn,360.);
            pitch_=std::clamp(pitch_+tilt,-89.,89.);
            zoom_=std::clamp(zoom_*scale,.25,4.);
            adjustCamera();
        });
    }
    cameras->addWidget(new QLabel(tr("拖动观察 · Shift 拖动改姿态 · 滚轮缩放")),1);
    radarRays_=new QCheckBox(tr("雷达射线"));
    radarRays_->setObjectName("libraryRadarRays");
    radarRays_->setChecked(true);
    radarRays_->setToolTip(tr("显示当前方向的入射射线和表面交点"));
    radarRays_->setStyleSheet("color:#e5f2f4");
    cameras->addWidget(radarRays_);
    previewPanel->addLayout(cameras);
    status_ = new QLabel(side);
    status_->setObjectName("libraryStatus");
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    sideLayout->addWidget(status_);
    right->addWidget(side);
    auto* results=new QWidget;
    auto* resultsLayout=new QVBoxLayout(results);
    resultsLayout->setContentsMargins(0,0,0,0);
    auto* resultControls=new QHBoxLayout;
    resultControls->addWidget(new QLabel(tr("传感测量")),1);
    product_=new QComboBox;
    product_->setObjectName("libraryMeasurementMode");
    resultControls->addWidget(product_);
    band_=new QComboBox;
    band_->setObjectName("librarySensorBand");
    resultControls->addWidget(band_);
    resultsLayout->addLayout(resultControls);
    measurement_.image=previewLabel("libraryMeasurementImage",tr("请选择模型"));
    measurement_.image->setMinimumHeight(150);
    resultsLayout->addWidget(measurement_.image,1);
    measurementStatus_=new QLabel(tr("使用草稿及左侧观察方向"));
    measurementStatus_->setTextFormat(Qt::PlainText);
    resultsLayout->addWidget(measurementStatus_);
    right->addWidget(results);
    right->setSizes({372,450});
    network_.setProxy(QNetworkProxy::NoProxy);
    connect(models_,&QComboBox::currentIndexChanged,this,[this](int index) {
        if (index>=0) select(entries_.at(models_->itemData(index).toUInt()));
    });
    connect(library_,&QComboBox::currentIndexChanged,this,[this]{showCatalog();});
    sensorRefresh_=new QTimer(this);
    sensorRefresh_->setSingleShot(true);
    sensorRefresh_->setInterval(420);
    connect(sensorRefresh_,&QTimer::timeout,this,[this]{preview(true);});
    connect(representation_,&QComboBox::currentIndexChanged,this,[this]{
        pickButton_->setChecked(false);
        pickRequest_=nullptr;
        preview(false);
        if (selected_.is_object() && selected_.value("large_asset",false)) preview(true);
    });
    connect(product_,&QComboBox::currentIndexChanged,this,[this]{
        updateSensorControls();
        adjustCamera();
        sensorRefresh_->stop();
        preview(true);
    });
    connect(band_,&QComboBox::currentIndexChanged,this,[this]{sensorRefresh_->stop();preview(true);});
    connect(radarRays_,&QCheckBox::toggled,this,[this]{adjustCamera();});
    connect(chamber_,&QCheckBox::toggled,this,[this]{adjustCamera();});
    connect(jet_,&QCheckBox::toggled,this,[this]{adjustCamera();});
    for (const auto* control : {windAzimuth_,windSpeed_})
        connect(control,&QDoubleSpinBox::valueChanged,this,[this]{adjustCamera();});
    for (const auto& lamp : lamps_) {
        connect(lamp.enabled,&QCheckBox::toggled,this,[this]{adjustCamera();});
        for (const auto* control : {lamp.azimuth,lamp.elevation,lamp.irradiance})
            connect(control,&QDoubleSpinBox::valueChanged,this,[this]{adjustCamera();});
    }
    for (const auto* angle : angles_) connect(angle,&QDoubleSpinBox::valueChanged,this,[this]{adjustCamera();});
    for (const auto* field : materials_) connect(field,&QLineEdit::textEdited,this,[this]{queueSensorPreview();});
    connect(regionsButton_,&QPushButton::clicked,this,[this]{editRegions();});
    connect(saveButton_,&QPushButton::clicked,this,[this]{save();});
    connect(importButton_,&QPushButton::clicked,this,[this]{importModel();});
    sweepTimer_=new QTimer(this);
    sweepTimer_->setTimerType(Qt::PreciseTimer);
    sweepTimer_->setInterval(80);
    connect(sweepTimer_,&QTimer::timeout,this,[this]{updateSweep();});
    connect(sweepButton_,&QPushButton::clicked,this,[this]{toggleSweep();});
    connect(experiment_,&QComboBox::currentIndexChanged,this,[this]{
        stopSweep();
        sensorRefresh_->stop();
        updateExperimentControls();
        adjustCamera();
        preview(true);
    });
    updateExperimentControls();
    connect(pickButton_,&QPushButton::toggled,this,[this](bool active){
        pickingCell_=active;
        if (active) stopSweep();
        pickButton_->setText(active?tr("点击体素表面"):tr("拾取体素"));
        visual_.image->setCursor(active?Qt::CrossCursor:Qt::OpenHandCursor);
    });
    auto* timer=new QTimer(this);
    connect(timer,&QTimer::timeout,this,[this]{
        for (auto* panel : {&visual_,&measurement_}) {
            sendCamera(*panel);
            readFrame(*panel);
            showFrame(*panel);
        }
        sweepButton_->setEnabled(sweepTimer_->isActive() || (experiment_->currentData()=="electromagnetic" &&
            !visual_.pixels.isNull() && !measurement_.pixels.isNull()));
        pickButton_->setEnabled(!visual_.pixels.isNull() && representation_->currentData()=="voxel");
    });
    timer->start(55);

    if (endpoint_.host().compare("localhost",Qt::CaseInsensitive)==0) endpoint_.setHost("127.0.0.1");
    if (!endpoint_.isValid() || endpoint_.scheme()!="http" || endpoint_.host()!="127.0.0.1" ||
        endpoint_.hasQuery() || endpoint_.hasFragment() || !endpoint_.userInfo().isEmpty()) {
        report(tr("模型后端须为回环 HTTP 地址")); return;
    }
    jsonRequest("POST","/sessions",{{"client_kind","qt"}},[this,model](const Json& json){
        session_=text(json,"client_id").toUtf8();
        importButton_->setEnabled(true);
        loadModels(model);
    });
}

void ModelLibraryDialog::closeEvent(QCloseEvent* event) {
    stopSweep();
    if (!session_.isEmpty()) request("DELETE","/sessions/"+QString::fromUtf8(session_));
    QDialog::closeEvent(event);
}

QNetworkReply* ModelLibraryDialog::request(const QByteArray& method,const QString& path,
                                          const QByteArray& body,const QByteArray& type,const QByteArray& after) {
    auto url=endpoint_;
    url.setPath("/api/v1"+path);
    QNetworkRequest options(url);
    ::vsgraysim::gui::authorizeServiceSession(options);
    options.setTransferTimeout(type=="model/gltf-binary"?30000:6000);
    options.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    if (!session_.isEmpty()) options.setRawHeader("X-Client-Id",session_);
    if (!after.isEmpty()) options.setRawHeader("X-After-Frame",after);
    if (!type.isEmpty()) options.setRawHeader("Content-Type",type);
    return network_.sendCustomRequest(options,method,body);
}

void ModelLibraryDialog::jsonRequest(const QByteArray& method,const QString& path,const Json& body,Reply action) {
    auto* pending=request(method,path,body.is_null()?QByteArray{}:QByteArray::fromStdString(body.dump()),
                          body.is_null()?QByteArray{}:QByteArray("application/json"));
    connect(pending,&QNetworkReply::finished,this,[this,pending,action=std::move(action)] {
        pending->deleteLater();
        const auto payload=pending->readAll();
        const auto json=Json::parse(payload.begin(),payload.end(),nullptr,false);
        if (pending->error()!=QNetworkReply::NoError) {
            report(json.is_object()?QString::fromStdString(json.value("message",pending->errorString().toStdString())):pending->errorString());
            busy_=false;
            saveButton_->setEnabled(selected_.is_object());
            return;
        }
        if (json.is_object()) action(json);
    });
}

void ModelLibraryDialog::loadModels(const QString& prefer) {
    jsonRequest("GET","/models",nullptr,[this,prefer](const Json& reply){
        entries_=reply.at("models");
        if (!prefer.isEmpty()) {
            const QSignalBlocker category(library_);
            for (const auto& item : entries_) if (text(item,"id")==prefer) {
                library_->setCurrentIndex(item.value("terrain",false)?1:0);
                break;
            }
        }
        showCatalog(prefer);
    });
}

void ModelLibraryDialog::showCatalog(const QString& prefer) {
    const QSignalBlocker guard(models_);
    models_->clear();
    const bool terrain=library_->currentData().toBool();
    importButton_->setVisible(!terrain);
    int match=0;
    uint i=0;
    for (const auto& item : entries_) {
        const auto index=i++;
        if (item.value("terrain",false)!=terrain) continue;
        if (text(item,"id")==prefer) match=models_->count();
        models_->addItem(text(item,"name")+" · "+text(item,"format"),index);
    }
    if (models_->count()) {
        models_->setCurrentIndex(match);
        select(entries_.at(models_->itemData(match).toUInt()));
    }
}

void ModelLibraryDialog::select(const Json& item) {
    stopSweep();
    pickButton_->setChecked(false);
    pickRequest_=nullptr;
    sweepStatus_->clear();
    sensorRefresh_->stop();
    const bool changedAsset=selected_.is_null() || selected_.at("id")!=item.at("id");
    selected_=item;
    models_->setToolTip(QString::fromStdString(item.value("library_path",std::string{})));
    label_->setText(text(item,"name"));
    details_->setText(text(item,"description"));
    for (size_t i=0;i<angles_.size();++i) {
        const QSignalBlocker angleSignals(angles_[i]);
        angles_[i]->setValue(item.at("rotation_deg").at(i).get<double>());
    }
    const auto properties = item.value("sensor_properties",Json::object());
    for (size_t i = 0; i < sensorFields.size(); ++i) {
        const auto* field = sensorFields[i].key;
        materials_[i]->setText(properties.contains(field)
            ? QString::number(properties.at(field).get<double>(),'g',11) : QString());
    }
    regions_=item.value("sensor_regions",Json::array());
    regionsButton_->setText(tr("编辑局部区域（%1）").arg(regions_.size()));
    regionsButton_->setEnabled(true);
    const QSignalBlocker guard(representation_);
    const auto previous=changedAsset && item.value("large_asset",false)
        ? QString("original") : representation_->currentData().toString();
    representation_->clear();
    representation_->addItem(item.at("has_voxel")==true?tr("体素表面"):tr("临时体素"),"voxel");
    if (!item.value("terrain",false) || item.value("mesh_terrain",false))
        representation_->addItem(tr("原模型"),"original");
    representation_->setCurrentIndex(std::max(0,representation_->findData(previous)));
    updateSensorControls();
    saveButton_->setEnabled(!busy_);
    adjustCamera();
    preview(false);
    preview(true);
}

void ModelLibraryDialog::queueSensorPreview() {
    sensorRefresh_->start();
}

void ModelLibraryDialog::updateExperimentControls() {
    const auto mode=experiment_->currentData().toString();
    const bool electromagnetic=mode=="electromagnetic";
    const bool dynamics=mode=="dynamics";
    const bool optical=mode=="optical";
    chamber_->setVisible(electromagnetic);
    flowControls_->setVisible(dynamics);
    lampControls_->setVisible(optical);
    sweepButton_->setVisible(electromagnetic);
    sweepStatus_->setVisible(electromagnetic);
    product_->setVisible(electromagnetic);
    band_->setVisible(!dynamics);
    const QSignalBlocker guard(product_);
    product_->clear();
    if (electromagnetic) {
        product_->addItem(tr("RCS 圆环图"),"rcs");
        product_->addItem(tr("雷达回波 I/Q"),"echo");
        experimentHint_->setText(tr("暗室吸波锥用于布景。右侧显示目标的 GPU 单站相干回波与按姿态采集的 RCS。"));
    } else if (dynamics) {
        experimentHint_->setText(tr("拖动模型或修改来流，观察青色示踪线绕过外包络、橙色喷气在下游扩散。"));
    } else if (optical) {
        product_->addItem(tr("可见光图"),"optical");
        experimentHint_->setText(tr("三盏灯可独立调节；右侧把各灯的 GPU 辐亮度在线性空间相加，保持曝光固定。"));
    } else {
        product_->addItem(tr("多波段成像"),"infrared");
        experimentHint_->setText(tr("切换观察波段，比较 TV 反射、SWIR 短波响应与 MWIR / LWIR 热辐射。使用模型材质和温度草稿。"));
    }
    updateSensorControls();
}

void ModelLibraryDialog::updateSensorControls() {
    const auto product=product_->currentData().toString();
    const bool radar=product=="echo" || product=="rcs";
    radarRays_->setVisible(radar);
    const auto previous=band_->currentData().toString();
    const QSignalBlocker guard(band_);
    band_->clear();
    if (radar) {
        band_->addItem(tr("X · 9.6 GHz"),"X");
        band_->addItem(tr("S · 3.0 GHz"),"S");
        band_->addItem(tr("C · 5.6 GHz"),"C");
        band_->addItem(tr("Ku · 15 GHz"),"Ku");
    } else if (product=="infrared") {
        band_->addItem(tr("中波 · MWIR"),"MWIR");
        band_->addItem(tr("长波 · LWIR"),"LWIR");
        band_->addItem(tr("短波 · SWIR"),"SWIR");
        band_->addItem(tr("可见光 · TV"),"TV");
    } else if (product=="optical") band_->addItem(tr("可见光 · TV"),"TV");
    band_->setCurrentIndex(std::max(0,band_->findData(previous)));
    band_->setEnabled(band_->count()>1);
}

void ModelLibraryDialog::editRegions() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("模型局部体素材质"));
    dialog.resize(490,380);
    auto draft=regions_;
    auto* layout=new QVBoxLayout(&dialog);
    auto* list=new QListWidget;
    layout->addWidget(list);
    auto* actions=new QHBoxLayout;
    auto* add=new QPushButton(tr("新增"));
    auto* edit=new QPushButton(tr("编辑"));
    auto* remove=new QPushButton(tr("删除"));
    for (auto* button : {add,edit,remove}) actions->addWidget(button);
    layout->addLayout(actions);
    auto* finish=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    layout->addWidget(finish);
    const auto refresh=[&](int row) {
        list->clear();
        for (const auto& item : draft) list->addItem(text(item,"name"));
        if (!draft.empty()) list->setCurrentRow(std::clamp(row,0,int(draft.size()-1)));
        add->setEnabled(draft.size()<assignmentLimit);
        edit->setEnabled(!draft.empty());
        remove->setEnabled(!draft.empty());
    };
    connect(add,&QPushButton::clicked,&dialog,[&]{
        if (auto region=regionEditor(&dialog,{{"name",tr("区域 %1").arg(draft.size()+1).toStdString()},
            {"min_m",{-1,-1,-1}},{"max_m",{1,1,1}},{"properties",Json::object()}})) {
            draft.push_back(*region);
            refresh(int(draft.size())-1);
        }
    });
    connect(edit,&QPushButton::clicked,&dialog,[&]{
        const auto row=list->currentRow();
        if (row>=0) if (auto region=regionEditor(&dialog,draft.at(row))) {
            draft[row]=*region;
            refresh(row);
        }
    });
    connect(remove,&QPushButton::clicked,&dialog,[&]{
        const auto row=list->currentRow();
        if (row<0) return;
        draft.erase(draft.begin()+row);
        refresh(row);
    });
    connect(finish,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(finish,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    refresh(0);
    if (dialog.exec()!=QDialog::Accepted) return;
    regions_=std::move(draft);
    regionsButton_->setText(tr("编辑局部区域（%1）").arg(regions_.size()));
    queueSensorPreview();
}

void ModelLibraryDialog::editCell(const Json& hit) {
    if (hit.at("cell").is_null()) { report(tr("未命中实体体素，请点击表面")); return; }
    const auto cell=hit.at("cell");
    const auto existing=std::find_if(regions_.begin(),regions_.end(),[&](const auto& region){
        return region.contains("cell") && region.at("cell")==cell;
    });
    if (existing==regions_.end() && regions_.size()>=assignmentLimit) {
        report(tr("档案赋值条目已达上限"));
        return;
    }
    const auto name=tr("体素 %1").arg(QString::fromStdString(cell.dump())).toStdString();
    const Json initial=existing==regions_.end() ? Json{{"name",name},{"cell",cell},{"properties",Json::object()}} : *existing;
    if (auto patch=regionEditor(this,initial)) {
        if (existing==regions_.end()) regions_.push_back(*patch);
        else *existing=*patch;
        regionsButton_->setText(tr("编辑局部区域（%1）").arg(regions_.size()));
        report(tr("体素边长 %1 m · 草稿已更新").arg(hit.at("size_m").get<double>(),0,'g',5));
        queueSensorPreview();
    }
}

void ModelLibraryDialog::preview(bool measurement) {
    auto& panel=measurement?measurement_:visual_;
    if (measurement && experiment_->currentData()=="dynamics") {
        ++panel.generation;
        panel.id.clear();
        panel.specification=nullptr;
        panel.pixels={};
        panel.image->setPixmap({});
        panel.image->setText(tr("气流示踪\n\n利用模型包络导引外部流线\n喷气随距离扩散并向下游输运"));
        measurementStatus_->setText(tr("运动学示意 · 速度为输入值 · CFD 压力、载荷和湍流数据待接入"));
        return;
    }
    if (!selected_.is_object()) return;
    if (measurement && selected_.value("large_asset",false) && representation_->currentData()=="original") {
        ++panel.generation;
        panel.id.clear();
        panel.specification=nullptr;
        panel.pixels={};
        panel.image->setPixmap({});
        panel.image->setText(tr("切换体素表面后计算传感图"));
        return;
    }
    Json body={{"model_id",selected_.at("id")},
               {"representation",measurement?"sensor":representation_->currentData().toString().toStdString()}};
    if (measurement) {
        const auto values=readProperties(materials_);
        if (!values) { measurementStatus_->setText(tr("草稿数值无效 · 等待修正")); return; }
        body["channel"]="measurement";
        const auto product=band_->currentData()=="TV" ? QString("optical") : product_->currentData().toString();
        body["sensor_preview"]={{"product",product.toStdString()},
            {"band",band_->currentData().toString().toStdString()},
            {"sensor_properties",*values},{"sensor_regions",regions_}};
    }
    if (body==panel.specification && (panel.opening || !panel.id.isEmpty())) return;
    panel.specification=std::move(body);
    panel.id.clear();
    panel.token.clear();
    panel.displayedCamera=0;
    ++panel.generation;
    panel.pixels={};
    panel.image->setPixmap({});
    panel.image->setText(measurement?tr("GPU 正在计算传感结果"):tr("正在渲染三维模型"));
    if (measurement) measurementStatus_->setText(tr("使用草稿及左侧观察方向"));
    openPreview(panel);
}

ModelLibraryDialog::Json ModelLibraryDialog::camera() const {
    Json rotation=Json::array();
    for (const auto* angle : angles_) rotation.push_back(angle->value());
    const auto product=product_->currentData().toString();
    const auto mode=experiment_->currentData().toString();
    Json experiment={{"mode",mode.toStdString()}};
    if (mode=="electromagnetic") experiment["chamber"]=chamber_->isChecked();
    if (mode=="dynamics") {
        experiment["wind_mps"]=windSpeed_->value();
        experiment["azimuth_deg"]=windAzimuth_->value();
        experiment["jet"]=jet_->isChecked();
    }
    if (mode=="optical") {
        auto& lamps=experiment["lamps"]=Json::array();
        for (const auto& lamp : lamps_) lamps.push_back({{"enabled",lamp.enabled->isChecked()},
            {"azimuth_deg",lamp.azimuth->value()},{"elevation_deg",lamp.elevation->value()},
            {"irradiance_w_m2",lamp.irradiance->value()}});
    }
    return {{"preset","area"},{"yaw_deg",yaw_},{"pitch_deg",pitch_},{"zoom",zoom_},
            {"input_revision",cameraRevision_},{"model_rotation_deg",rotation},
            {"model_experiment",std::move(experiment)},
            {"radar_rays",radarRays_->isChecked() && (product=="echo" || product=="rcs")}};
}

void ModelLibraryDialog::openPreview(Preview& panel) {
    if (panel.opening || !panel.specification.is_object()) return;
    const auto generation=panel.generation;
    auto body=panel.specification;
    body["camera"]=camera();
    if (&panel==&visual_ && pickRequest_.is_object()) body["camera"]["pick_cell"]=pickRequest_;
    panel.sentCamera=cameraRevision_;
    panel.opening=true;
    auto* pending=request("POST","/views",QByteArray::fromStdString(body.dump()),"application/json");
    connect(pending,&QNetworkReply::finished,this,[this,pending,&panel,generation] {
        panel.opening=false;
        pending->deleteLater();
        if (generation!=panel.generation) { openPreview(panel); return; }
        const auto data=pending->readAll();
        const auto reply=Json::parse(data.begin(),data.end(),nullptr,false);
        if (pending->error()==QNetworkReply::NoError && reply.is_object() && reply.contains("view_id")) {
            panel.id=text(reply,"view_id");
            readFrame(panel);
            return;
        }
        panel.image->setText(reply.is_object() ?
            QString::fromStdString(reply.value("message",pending->errorString().toStdString())) : pending->errorString());
    });
}

void ModelLibraryDialog::sendCamera(Preview& panel) {
    if (panel.sendingCamera || panel.id.isEmpty() || panel.sentCamera==cameraRevision_) return;
    panel.sendingCamera=true;
    const auto generation=panel.generation;
    panel.sentCamera=cameraRevision_;
    auto next=camera();
    if (&panel==&visual_ && pickRequest_.is_object()) next["pick_cell"]=pickRequest_;
    auto* pending=request("PUT","/views/"+panel.id+"/camera",QByteArray::fromStdString(next.dump()),"application/json");
    connect(pending,&QNetworkReply::finished,this,[this,pending,&panel,generation] {
        pending->deleteLater();
        panel.sendingCamera=false;
        if (generation!=panel.generation || pending->error()==QNetworkReply::NoError) return;
        panel.id.clear();
        if (isVisible()) openPreview(panel);
    });
}

void ModelLibraryDialog::readFrame(Preview& panel) {
    if (panel.fetching || panel.id.isEmpty()) return;
    panel.fetching=true;
    const auto generation=panel.generation;
    auto* pending=request("GET","/views/"+panel.id+"/frame",{}, {}, panel.token);
    connect(pending,&QNetworkReply::finished,this,[this,pending,&panel,generation] {
        panel.fetching=false;
        pending->deleteLater();
        if (generation!=panel.generation) return;
        if (pending->error()!=QNetworkReply::NoError) {
            panel.id.clear();
            panel.pixels={};
            panel.image->setPixmap({});
            panel.image->setText(tr("视口不可用，请重新选择模型"));
            return;
        }
        if (pending->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==204) return;
        panel.token=pending->rawHeader("X-Frame-Token");
        bool validRevision=false;
        const auto revision=pending->rawHeader("X-Camera-Revision").toULongLong(&validRevision);
        if (!validRevision || revision<panel.displayedCamera || revision>cameraRevision_) return;
        if (panel.pixels.loadFromData(pending->readAll(),"JPEG")) {
            panel.displayedCamera=revision;
            panel.lastSize={};
            if (&panel==&measurement_)
                measurementStatus_->setText(revision==cameraRevision_ ? tr("GPU 测量已更新 · 当前草稿")
                                              : tr("GPU 测量正在跟随姿态"));
            showFrame(panel);
            if (&panel==&visual_ && pickRequest_.is_object()) {
                const auto header=pending->rawHeader("X-Cell-Pick");
                const auto hit=Json::parse(header.begin(),header.end(),nullptr,false);
                if (hit.is_object() && hit.at("seq")==pickRequest_.at("seq")) {
                    pickRequest_=nullptr;
                    editCell(hit);
                }
            }
        }
    });
}

void ModelLibraryDialog::showFrame(Preview& panel) {
    if (!panel.pixels.isNull() && panel.image->size()!=panel.lastSize) {
        panel.lastSize=panel.image->size();
        panel.image->setPixmap(panel.pixels.scaled(panel.lastSize,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    }
}

void ModelLibraryDialog::adjustCamera() {
    ++cameraRevision_;
    if (experiment_->currentData()=="dynamics") {
        measurementStatus_->setText(tr("运动学示意 · 来流 %1 m/s · 喷气 %2 · CFD 数据待接入")
            .arg(windSpeed_->value(),0,'f',1).arg(jet_->isChecked()?tr("开启"):tr("关闭")));
    } else measurementStatus_->setText(tr("正在更新当前观察方向和实验条件"));
}

void ModelLibraryDialog::toggleSweep() {
    if (sweepTimer_->isActive()) { stopSweep(); return; }
    sweepStartYaw_=yaw_;
    sweepClock_.start();
    sweepButton_->setText(tr("停止扫描"));
    sweepStatus_->setText(tr("0° / 360°"));
    sweepTimer_->start();
}

void ModelLibraryDialog::updateSweep() {
    const double angle=360.*std::min(sweepClock_.elapsed(),sweepDurationMs)/sweepDurationMs;
    yaw_=std::remainder(sweepStartYaw_+angle,360.);
    sweepStatus_->setText(tr("%1° / 360°").arg(int(angle)));
    adjustCamera();
    if (angle>=360.) stopSweep(true);
}

void ModelLibraryDialog::stopSweep(bool completed) {
    if (!sweepTimer_->isActive()) return;
    sweepTimer_->stop();
    sweepButton_->setText(tr("自动扫一圈"));
    sweepStatus_->setText(completed ? tr("已完成 360°") : tr("扫描已停止"));
}

bool ModelLibraryDialog::eventFilter(QObject* watched,QEvent* event) {
    if (watched!=visual_.image) return QDialog::eventFilter(watched,event);
    if (event->type()==QEvent::MouseButtonDblClick &&
        static_cast<QMouseEvent*>(event)->button()==Qt::LeftButton) {
        stopSweep();
        yaw_=pitch_=0.;
        zoom_=1.;
        adjustCamera();
        return true;
    }
    if (event->type()==QEvent::MouseButtonPress) {
        const auto* mouse=static_cast<QMouseEvent*>(event);
        if (mouse->button()!=Qt::LeftButton) return false;
        stopSweep();
        if (pickingCell_ && !visual_.image->pixmap().isNull()) {
            const auto size=visual_.image->pixmap().deviceIndependentSize();
            const auto viewport=visual_.image->contentsRect();
            const QPointF origin=viewport.center()-QPointF(size.width()*.5,size.height()*.5);
            const auto point=mouse->position()-origin;
            const double x=point.x()/size.width(),y=point.y()/size.height();
            if (x>=0. && x<=1. && y>=0. && y<=1.) {
                pickButton_->setChecked(false);
                adjustCamera();
                pickRequest_={{"seq",cameraRevision_},{"x",x},{"y",y}};
            }
            return true;
        }
        dragPosition_=mouse->position().toPoint();
        poseDrag_=mouse->modifiers().testFlag(Qt::ShiftModifier);
        visual_.image->setCursor(Qt::ClosedHandCursor);
        return true;
    }
    if (event->type()==QEvent::MouseButtonRelease) visual_.image->setCursor(Qt::OpenHandCursor);
    if (event->type()==QEvent::MouseMove) {
        const auto* mouse=static_cast<QMouseEvent*>(event);
        if (!(mouse->buttons()&Qt::LeftButton)) return false;
        const auto next=mouse->position().toPoint();
        const auto delta=next-dragPosition_;
        dragPosition_=next;
        constexpr double orbitDegreesPerPixel=.008*180./3.14159265358979323846;
        if (poseDrag_) {
            angles_[1]->setValue(std::remainder(angles_[1]->value()+delta.x()*orbitDegreesPerPixel,360.));
            angles_[0]->setValue(std::clamp(angles_[0]->value()+delta.y()*orbitDegreesPerPixel,-180.,180.));
            return true;
        }
        yaw_=std::remainder(yaw_+delta.x()*orbitDegreesPerPixel,360.);
        pitch_=std::clamp(pitch_+delta.y()*orbitDegreesPerPixel,-89.,89.);
        adjustCamera();
        return true;
    }
    if (event->type()==QEvent::Wheel) {
        stopSweep();
        const auto* wheel=static_cast<QWheelEvent*>(event);
        zoom_=std::clamp(zoom_*std::pow(.82,wheel->angleDelta().y()/120.),.25,4.);
        adjustCamera();
        return true;
    }
    return QDialog::eventFilter(watched,event);
}

void ModelLibraryDialog::save() {
    if (!selected_.is_object() || busy_) return;
    const auto properties=readProperties(materials_);
    if (!properties) { report(tr("请检查传感材质的取值范围")); return; }
    busy_=true;
    saveButton_->setEnabled(false);
    const auto id=text(selected_,"id");
    auto rotation=Json::array();
    for (const auto* angle : angles_) rotation.push_back(angle->value());
    jsonRequest("PUT","/models/"+id,{{"expected_revision",selected_.at("revision")},
        {"name",label_->text().toStdString()},{"rotation_deg",rotation},{"sensor_properties",*properties},
        {"sensor_regions",regions_}},[this,id](const Json&){
        busy_=false;
        loadModels(id);
        report(tr("共享模型档案已保存"));
    });
}

void ModelLibraryDialog::importModel() {
    if (busy_) return;
    QFile file(QFileDialog::getOpenFileName(this,tr("导入自包含模型"),{},tr("GLB 模型 (*.glb)")));
    if (file.fileName().isEmpty()) return;
    if (!file.open(QIODevice::ReadOnly) || file.size()>24*1024*1024) {
        report(tr("请选择不超过 24 MiB 的 GLB")); return;
    }
    busy_=true;
    importButton_->setEnabled(false);
    report(tr("正在导入模型"));
    auto* pending=request("POST","/models",file.readAll(),"model/gltf-binary");
    connect(pending,&QNetworkReply::finished,this,[this,pending] {
        busy_=false;
        importButton_->setEnabled(true);
        pending->deleteLater();
        const auto payload=pending->readAll();
        const auto json=Json::parse(payload.begin(),payload.end(),nullptr,false);
        if (pending->error()==QNetworkReply::NoError && json.is_object()) loadModels(text(json,"id"));
        else report(json.is_object()?QString::fromStdString(json.value("message",std::string("导入失败"))):pending->errorString());
    });
}

void ModelLibraryDialog::report(const QString& message) { status_->setText(message); }
}
