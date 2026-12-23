#include <QTimeEdit>
#include <QCheckBox>
#include "SimulationDirectorWindow.h"
#include "SimulationServicePanel.h"
#include "SimulationWorkerClient.h"
#include "voxel/EarthScreen.h"
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QTreeWidget>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkReply>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

namespace vsgraysim::gui {
namespace {
QString str(const nlohmann::json& value,const char* key){
    return QString::fromStdString(value.value(key,std::string{}));
}
}
SimulationDirectorWindow::SimulationDirectorWindow(const QUrl& url,const QString& run,const QString& node) {
    setWindowTitle(tr("仿真主控 · 全局观察"));
    resize(1350,840);
    client_=new SimulationWorkerClient(this);
    auto* shell=new QWidget;
    setCentralWidget(shell);
    auto* root=new QHBoxLayout(shell);
    auto* left=new QVBoxLayout;
    auto* top=new QHBoxLayout;
    auto* globe=new QPushButton(tr("三维地球"));
    auto* scene=new QPushButton(tr("局部地形"));
    frame_=new QLabel(tr("正在连接后台视口"));
    frame_->setTextFormat(Qt::PlainText);frame_->setWordWrap(true);
    top->addWidget(globe);top->addWidget(scene);top->addWidget(frame_,1);
    left->addLayout(top);
    screen_=new EarthScreen;
    screen_->setObjectName("directorEarth");
    screen_->changed=[this]{++camera_;};
    globe->setObjectName("directorGlobe");scene->setObjectName("directorLocal");
    connect(globe,&QPushButton::clicked,this,[this]{screen_->focus(920.);});
    connect(scene,&QPushButton::clicked,this,[this]{screen_->focus(1.);});
    left->addWidget(screen_,1);
    clock_=new QLabel;
    clock_->setObjectName("directorClock");
    clock_->setTextFormat(Qt::PlainText);
    auto* row=new QHBoxLayout;
    row->addWidget(clock_,1);
    commands_=new QWidget;
    auto* controls=new QHBoxLayout(commands_);
    controls->setContentsMargins(0,0,0,0);
    auto button=[&](const char* op,const QString& label){
        auto* b=new QPushButton(label);
        b->setObjectName(op);
        controls->addWidget(b);
        connect(b,&QPushButton::clicked,this,[this,op]{
            if(QString::fromLatin1(op)=="stop"&&QMessageBox::question(this,tr("停止世界"),
                tr("将停止所有席位所在的当前仿真实例。确定继续？"))!=QMessageBox::Yes)return;
            client_->command(op);refresh(client_->status());
        });
        return b;
    };
    play_=button("play",tr("运行"));pause_=button("pause",tr("暂停"));
    step_=button("step",tr("单步"));save_=button("checkpoint",tr("保存检查点"));
    stop_=button("stop",tr("停止"));recover_=button("recover",tr("恢复检查点"));
    row->addWidget(commands_);left->addLayout(row);root->addLayout(left,1);

    auto* scroll=new QScrollArea;
    scroll->setWidgetResizable(true);scroll->setMinimumWidth(344);scroll->setMaximumWidth(392);
    auto* side=new QWidget;
    auto* layout=new QVBoxLayout(side);
    auto* environment=new QGroupBox(tr("世界环境"));
    auto* box=new QVBoxLayout(environment);
    sample_=new QLabel;
    sample_->setObjectName("directorWeather");sample_->setWordWrap(true);box->addWidget(sample_);
    editor_=new QWidget;
    auto* form=new QFormLayout(editor_);
    form->setContentsMargins(0,4,0,0);
    preset_=new QComboBox;
    preset_->setObjectName("weatherPreset");
    for(const auto& [id,name]:std::initializer_list<std::pair<const char*,const char*>>{
        {"","保持当前天气"},{"clear","晴天"},{"cloudy","多云"},{"overcast","阴天"},{"fog","雾"},
        {"light_rain","小雨"},{"rain","中雨"},{"heavy_rain","大雨"},{"thunderstorm","雷雨"},
        {"light_snow","小雪"},{"snow","中雪"},{"heavy_snow","大雪"}})preset_->addItem(name,id);
    temp_=new QDoubleSpinBox;
    temp_->setObjectName("airTemperature");temp_->setRange(-80.1,60.);temp_->setDecimals(1);
    temp_->setSpecialValueText(tr("随预设"));temp_->setSuffix(" °C");
    utc_=new QTimeEdit;
    utc_->setDisplayFormat("HH:mm:ss");utc_->setObjectName("directorUtc");utc_->setEnabled(false);
    setUtc_=new QCheckBox(tr("指定 UTC"));setUtc_->setObjectName("setDirectorUtc");
    connect(setUtc_,&QCheckBox::toggled,utc_,&QTimeEdit::setEnabled);
    form->addRow(setUtc_,utc_);
    duration_=new QDoubleSpinBox;
    duration_->setRange(0.,3600.);duration_->setDecimals(1);duration_->setSuffix(" s");duration_->setSpecialValueText(tr("立即"));
    form->addRow(tr("天气"),preset_);form->addRow(tr("气温"),temp_);form->addRow(tr("过渡时间"),duration_);
    apply_=new QPushButton(tr("应用到整个世界"));apply_->setObjectName("applyWeather");form->addRow(apply_);
    box->addWidget(editor_);layout->addWidget(environment);
    auto* metrics=new QGroupBox(tr("计算资源"));
    auto* stats=new QVBoxLayout(metrics);
    resources_=new QLabel;resources_->setTextFormat(Qt::PlainText);resources_->setObjectName("directorResources");
    stats->addWidget(resources_);layout->addWidget(metrics);
    detailButton_=new QPushButton(tr("节点、进程与装备明细"));
    detailButton_->setObjectName("directorResourceOpen");
    detailButton_->hide();stats->addWidget(detailButton_);
    detail_=new QDialog(this);
    detail_->setObjectName("directorResourceDialog");
    detail_->setWindowTitle(tr("实例计算资源"));
    detail_->resize(960,570);
    auto* details=new QVBoxLayout(detail_);
    detailTitle_=new QLabel;details->addWidget(detailTitle_);
    table_=new QTreeWidget;
    table_->setObjectName("directorResourceRows");
    table_->setHeaderLabels({tr("对象"),tr("节点 / PID"),tr("状态"),tr("P95 (ms)"),tr("吞吐量"),tr("资源与计时")});
    table_->setColumnWidth(0,192);table_->setColumnWidth(1,158);table_->setColumnWidth(2,104);
    table_->setColumnWidth(3,100);table_->setColumnWidth(4,120);
    table_->setRootIsDecorated(false);table_->setUniformRowHeights(true);
    table_->setStyleSheet("QTreeWidget{border:0}QTreeWidget::item{height:28px}QHeaderView::section{background:#1e394e;color:#bdd9ed;border:0;padding:6px;text-align:left}");
    details->addWidget(table_);
    details->addWidget(new QLabel(tr("节点显示最慢装备进程 P95 和总产出，无装备时显示世界推演。共享批次耗时不可相加，未采样项显示为 —。")));
    connect(detailButton_,&QPushButton::clicked,this,[this]{
        detail_->show();detail_->raise();refreshResources(client_->status());
    });
    panel_=new SimulationServicePanel(*client_,url,run,side);
    panel_->locate=[this](double x,double y,double z){
        const auto target=Json::array({x,y,z});
        if(screen_->target==target)return;
        if(!screen_->target)screen_->focus(.25,target);
        else {screen_->target=target;++camera_;}
    };
    layout->addWidget(panel_);layout->addStretch();
    scroll->setWidget(side);root->addWidget(scroll);
    setStyleSheet("QMainWindow,QWidget{background:#101f2f;color:#dbebf6;font-size:14px}"
        "QGroupBox{border:1px solid #314961;border-radius:6px;margin-top:11px;padding-top:10px}"
        "QGroupBox::title{color:#8dd5ff;subcontrol-origin:margin;left:9px}"
        "QPushButton,QDoubleSpinBox,QComboBox,QPlainTextEdit{background:#1e344a;border:1px solid #395670;border-radius:4px;padding:5px}"
        "QPushButton:hover{background:#295072} QPushButton:disabled{color:#70899d}"
        "QPushButton#play:enabled,QPushButton#applyWeather:enabled{background:#136594}"
        "QLabel#directorWeather,QLabel#directorClock{color:#99dbff;font-weight:bold}");
    connect(apply_,&QPushButton::clicked,this,[this]{
        Json args={{"duration_s",duration_->value()}};
        if(preset_->currentIndex()>0)args["preset"]=preset_->currentData().toString().toStdString();
        if(temp_->value()>temp_->minimum())args["temperature_c"]=temp_->value();
        if(setUtc_->isChecked())args["utc_seconds"]=QTime(0,0).secsTo(utc_->time());
        if(args.size()==1){client_->serviceNotice(tr("请选择天气、气温或 UTC 时刻"));return;}
        client_->setWeather(revision_.toStdString(),args);
        refresh(client_->status());
    });
    client_->changed=[this](const Json& value){refresh(value);};
    client_->connectDirector(url,run,node);
    auto* timer=new QTimer(this);
    connect(timer,&QTimer::timeout,this,[this]{if(!disconnecting_){client_->poll();pumpView();}});
    timer->start(32);
}

void SimulationDirectorWindow::closeEvent(QCloseEvent* event){
    // Keep the event loop alive for the session DELETE. Otherwise destruction
    // of QNetworkAccessManager cancels it and the encoder holds a camera slot.
    if(client_->serviceClient_.isEmpty()){event->accept();return;}
    event->ignore();
    if(disconnecting_)return;
    disconnecting_=true;
    detail_->hide();
    setEnabled(false);
    client_->changed={};
    const auto finish=[this]{
        if(!disconnecting_)return;
        client_->serviceClient_.clear();
        close();
    };
    QTimer::singleShot(500,this,finish);
    client_->request("DELETE","/sessions/"+client_->serviceClient_,nullptr,
                     [finish](Json,bool){finish();});
}

void SimulationDirectorWindow::refresh(const Json& s){
    const auto access=s.value("access",Json::object());
    const bool host=access.value("role","")=="owner";
    const auto state=str(s,"state");
    const bool ready=s.value("initialized",false)&&(state=="running"||state=="paused"||state=="waiting_for_leases");
    const bool available=ready&&host&&!client_->commandPending();
    commands_->setVisible(host);editor_->setVisible(host&&ready);
    for(auto* b:{play_,pause_,step_,save_,stop_})b->setVisible(state!="fault");
    stop_->setEnabled(available);
    recover_->setVisible(state=="fault");
    recover_->setEnabled(host&&!client_->commandPending()&&s.value("recoverable",false));
    play_->setEnabled(available&&state=="paused");pause_->setEnabled(available&&state!="paused");
    step_->setEnabled(available&&state=="paused");save_->setEnabled(available);
    apply_->setEnabled(available&&s.contains("world_weather"));
    const auto scope=client_->serviceClient_+"/"+str(s,"generation_id");
    if(scope!=scope_||!ready){
        if(scope!=scope_||!view_.isEmpty())closeView();
        scope_=scope;revision_.clear();
    }
    const auto clock=s.value("clock",Json::object());
    clock_->setProperty("worldTick",str(clock,"tick"));
    clock_->setProperty("worldRevision",str(clock,"state_revision"));
    clock_->setProperty("phase",state);
    const auto phase=state=="fault"?tr("后台异常"):state=="stopped"?tr("已停止"):state=="running"?tr("运行中"):state=="paused"?tr("暂停"):state=="waiting_for_leases"?tr("等待订阅"):state;
    clock_->setText(tr("%1  ·  %2  ·  第 %3 步  ·  %4 s").arg(host?tr("主控席"):tr("观察席"),phase,str(clock,"tick"))
        .arg(clock.value("sim_time_s",0.),0,'f',2));
    setWindowTitle(tr("仿真主控  /  %1  /  %2").arg(str(s,"scenario_name"),str(s,"run_id")));
    if(ready && view_.isEmpty()&&std::chrono::steady_clock::now()>=retryAt_)frame_->setText(tr("正在加载后台三维画面"));
    if(!ready)frame_->setText(s.contains("error")?str(s,"error"):tr("等待世界就绪"));
    if(s.contains("world_weather")){
        const auto& w=s.at("world_weather");
        if(revision_!=str(w,"revision")){
            revision_=str(w,"revision");preset_->setCurrentIndex(0);temp_->setValue(temp_->minimum());duration_->setValue(0.);setUtc_->setChecked(false);
        }
        auto name=[this](const QString& id){return preset_->itemText(preset_->findData(id));};
        auto text=tr("%1    %2 °C    风速 %3 m/s").arg(name(str(w,"preset"))).arg(w.at("temperature_k").get<double>()-273.15,0,'f',1)
            .arg(w.at("wind_speed_mps").get<double>(),0,'f',1);
        if(w.value("remaining_s",0.)>0)text+=tr("\n→ %1    %2 °C    剩余 %3 s").arg(name(str(w,"target_preset")))
            .arg(w.at("target_temperature_k").get<double>()-273.15,0,'f',1).arg(w.at("remaining_s").get<double>(),0,'f',1);
        if(w.contains("utc_seconds")){
            const auto utc=QTime(0,0).addSecs(w.at("utc_seconds").get<int>());
            if(!setUtc_->isChecked())utc_->setTime(utc);
            text+="\nUTC  "+utc.toString("HH:mm:ss");
        }
        sample_->setText(text);
    }else sample_->setText(tr("等待世界采样"));
    const auto r=s.value("resource_summary",Json::object());
    const auto metric=[&](const char* key){return r.contains(key)?QString::number(r.at(key).get<double>(),'f',1):QString("—");};
    resources_->setText(tr("%1   ·   %2 项任务   ·   待处理 %3\n节点 CPU %4%     GPU %5%\n仿真周期 P95    %6 ms")
        .arg(str(r,"node")).arg(r.value("tasks",0)).arg(r.contains("pending")?QString::number(r.at("pending").get<int>()):"—")
        .arg(metric("cpu_busy_pct"),metric("gpu_busy_pct"),metric("cycle_p95_ms")));
    if(r.contains("remote_nodes")&&!r.at("remote_nodes").empty()){
        QStringList nodes;
        for(const auto& node:r.at("remote_nodes"))nodes<<QString::fromStdString(node.get<std::string>());
        resources_->setText(resources_->text()+tr("\n计算节点  ")+nodes.join(" / "));
    }
    refreshResources(s);
    panel_->updateStatus(s);
}

void SimulationDirectorWindow::refreshResources(const Json& s){
    const bool allowed=s.contains("resource_details")&&s.contains("access")&&str(s.at("access"),"role")=="owner";
    detailButton_->setVisible(allowed);
    if(!allowed){detail_->hide();table_->clear();return;}
    if(!detail_->isVisible())return;
    const auto& data=s.at("resource_details");
    detailTitle_->setText(!data.value("cluster_enabled",false)?tr("本机运行"):
        data.value("cluster_online",false)?tr("集群在线"):tr("集群心跳超时"));
    static const QMap<QString,QString> roles={{"world","世界推演"},{"measurement","装备计算"},{"render","三维渲染"},
        {"encoder","画面编码"},{"view","渲染及编码"}};
    static const QMap<QString,QString> phases={{"ready","就绪"},{"running","运行中"},{"paused","已暂停"},{"idle","空闲"},
        {"busy","计算中"},{"online","在线"},{"offline","离线"},{"draining","排空中"},{"waiting_lease","等待订阅"},
        {"enabled","工作中"},{"off","关机"},{"parked","挂起"},{"loading","加载中"},{"warming","预热中"},
        {"queued","排队中"},{"fault","异常"},{"recovering","恢复中"},{"stopped","已停止"},{"standby","待机"},{"held","保持"}};
    int index=0;
    auto line=[&](QStringList cells,bool heading=false){
        auto* row=table_->topLevelItem(index);
        if(!row)row=new QTreeWidgetItem(table_);
        row->setFirstColumnSpanned(heading);
        for(int i=0;i<table_->columnCount();++i){
            row->setText(i,cells.value(i));
            row->setForeground(i,QColor(heading?"#80dafa":"#dfedf8"));
            row->setBackground(i,QColor(heading?"#173145":"#102334"));
        }
        ++index;
    };
    table_->setUpdatesEnabled(false);
    for(auto key:{"nodes","processes","devices"}){
        const auto& list=data.at(key);
        const QString group=key==QString("nodes")?tr("计算节点"):key==QString("devices")?tr("装备通道"):tr("后台进程");
        line({group+"  ·  "+QString::number(list.size())},true);
        for(const auto& row:list){
            auto metric=[&](const char* name,QString suffix={},int precision=1){
                if(!row.contains(name)||!row.at(name).is_number())return QString("—");
                return QString::number(row.at(name).get<double>(),'f',precision)+suffix;
            };
            const auto kind=str(row,"kind"),state=str(row,"state"),unit=str(row,"unit");
            const bool node=kind=="node";
            const auto name=node?str(row,"node"):kind=="equipment"?str(row,"name"):roles.value(kind,kind);
            auto info=node?(row.value("local",false)?tr("本机"):tr("心跳 ")+metric("heartbeat_ms"," ms",0)):str(row,"node");
            if(info.isEmpty())info=tr("未分配");
            if(row.contains("pid"))info+=" · "+QString::number(row.at("pid").get<int>());
            const auto usage=node?"CPU "+metric("cpu_pct","%")+" · GPU "+metric("gpu_pct","%"):
                kind=="equipment"?(row.value("shared_batches",0)?tr("含共享批次"):row.contains("p95_ms")?tr("独立批次"):tr("尚无样本")):
                row.contains("rpc_p95_ms")?tr("往返 ")+metric("rpc_p95_ms"," ms",2):tr("内存 ")+metric("rss_mib"," MiB",0);
            line({name,info,phases.value(state,state),metric("p95_ms",{},2),
                metric("rate",unit=="step"?" 步/s":unit=="frame"?" 帧/s":" 份/s",2),usage});
        }
    }
    while(table_->topLevelItemCount()>index)delete table_->takeTopLevelItem(index);
    table_->setUpdatesEnabled(true);
}

void SimulationDirectorWindow::closeView(){
    if(!view_.isEmpty()&&scope_.startsWith(client_->serviceClient_+"/"))
        client_->request("DELETE","/views/"+view_,nullptr,[](Json,bool){});
    view_.clear();token_.clear();sent_=0;
    screen_->image({});screen_->setProperty("frameTick",QVariant());
    screen_->focus(1.);
}

void SimulationDirectorWindow::pumpView(){
    if(!isVisible()||isMinimized()||client_->serviceClient_.isEmpty()||
        std::chrono::steady_clock::now()<retryAt_)return;
    const auto& state=client_->status();
    if(!state.value("initialized",false)||state.value("state","")=="fault"||state.value("state","")=="stopped")return;
    const auto scope=scope_;
    if(!sending_&&camera_!=sent_){
        const auto version=camera_;
        auto camera=screen_->camera();
        const bool globe=screen_->navigation.zoom>180.;
        camera["preset"]=globe?"globe":"scene";
        camera["zoom"]=std::clamp(screen_->navigation.zoom/(globe?920.:1.),(!globe&&screen_->target) ? .004 : .25,4.);
        camera["input_revision"]=version;
        if(globe)camera.erase("focus_m");
        const auto view=view_;
        const bool open=view.isEmpty();
        sending_=true;
        client_->request(open?"POST":"PUT",open?"/views":"/views/"+view+"/camera",
            open?Json{{"run_id",client_->serviceRun_.toStdString()},{"expected_generation_id",state.at("generation_id")},{"camera",camera}}:camera,
            [this,scope,version,open,view](Json reply,bool ok){
                sending_=false;
                if(scope!=scope_||view!=view_)return;
                if(!ok){
                    retryAt_=std::chrono::steady_clock::now()+std::chrono::seconds(2);
                    frame_->setText(str(reply,"message"));
                    if(!open)closeView();
                    return;
                }
                if(open)view_=str(reply,"view_id");
                sent_=version;
            });
    }
    if(reading_||view_.isEmpty())return;
    auto url=client_->serviceUrl_;
    url.setPath("/api/v1/views/"+view_+"/frame");
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(5000);
    request.setRawHeader("X-Client-Id",client_->serviceClient_.toUtf8());
    request.setRawHeader("X-Wait-For-Frame","1");
    if(!token_.isEmpty())request.setRawHeader("X-After-Frame",token_);
    reading_=true;
    auto* reply=client_->network_.get(request);
    connect(reply,&QNetworkReply::finished,this,[this,reply,scope,view=view_]{
        reading_=false;reply->deleteLater();
        if(scope!=scope_||view!=view_)return;
        const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if(status==204)return;
        QPixmap pixels;
        if(status==200&&pixels.loadFromData(reply->readAll(),"JPEG")){
            token_=reply->rawHeader("X-Frame-Token");
            const auto tick=reply->rawHeader("X-Sim-Tick");
            screen_->image(std::move(pixels));screen_->setProperty("frameTick",tick);
            screen_->setProperty("frameRevision",reply->rawHeader("X-Snapshot-Revision"));
            screen_->setProperty("cameraRevision",reply->rawHeader("X-Camera-Revision"));
            frame_->setText(tr("后台 Vulkan  ·  画面步 %1  ·  渲染 %2 ms").arg(QString::fromLatin1(tick),QString::fromLatin1(reply->rawHeader("X-Render-Ms"))));
        }else if(status!=0){closeView();frame_->setText(tr("正在重新连接三维视口"));}
    });
}
}
