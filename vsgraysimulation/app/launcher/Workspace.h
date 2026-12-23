#pragma once
#include "WorkspaceStyle.h"
#include <QTabWidget>
#include "MonitorFeed.h"
#include "WorldLobby.h"
#include "ServiceSession.h"
#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkProxy>
#include <QProcess>
#include <QPushButton>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>
#include <QUuid>

namespace vsgraysim::gui {
class Workspace final : public QWidget {
    using Json=QJsonObject;
    QNetworkAccessManager net;
    MonitorFeed feed{net};
    QUrl origin{qEnvironmentVariable("VSGRAYSIM_SERVICE_URL","http://127.0.0.1:8765")};
    WorldLobby* lobby=new WorldLobby(net,origin);
    QTabWidget* pages=new QTabWidget;
    QString session,account;
    bool multiNode=false;
    QLabel *status=new QLabel,*note=new QLabel,*description=new QLabel;
    QComboBox *projects=new QComboBox,*versions=new QComboBox;
    QTableWidget* runs=new QTableWidget(0,6);
    LobbyViews* runViews=new LobbyViews(runs,LobbySection::Instances);
    QPushButton *online=new QPushButton("上线到大厅"),*start=new QPushButton("创建个人实验"),*design=new QPushButton("场景设计"),
        *manager=new QPushButton("任务管理"),*sim=new QPushButton("仿真主控"),*display=new QPushButton("打开显控");
    bool connected=false,submitting=false,remote=false,reported=false,cardMode=true;
    const bool report=QCoreApplication::arguments().contains("--report-once");
    int revision=0;
    Json selected()const{return projects->currentData().toJsonObject();}
    QString runId() const {
        const auto* it=runs->item(runs->currentRow(),0);
        return it?it->text():QString{};
    }
    bool sharedRun()const{
        auto* item=runs->item(runs->currentRow(),0);
        return item&&item->data(Qt::UserRole).toBool();
    }
    void setupViewSwitch(){
        auto* bar=new QWidget;
        auto* layout=new QHBoxLayout(bar);
        layout->setContentsMargins(0,0,0,6);layout->setSpacing(0);
        auto* group=new QButtonGroup(bar);
        for(bool cards:{true,false}){
            auto* button=new QToolButton;
            button->setObjectName(cards?"viewCards":"viewList");
            button->setCheckable(true);
            button->setText(cards?"卡片":"列表");
            button->setToolTip(cards?"切换为卡片视图":"切换为列表视图");
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            QPixmap icon(32,32);icon.fill(Qt::transparent);icon.setDevicePixelRatio(2);
            QPainter pen(&icon);
            pen.setPen(Qt::NoPen);pen.setBrush(QColor("#acccf4"));
            if(cards){
                for(int x:{1,9})for(int y:{1,9})pen.drawRect(x,y,6,6);
            }else{
                for(int y:{2,7,12}){pen.drawRect(1,y,2,2);pen.drawRect(5,y,10,2);}
            }
            pen.end();button->setIcon(QIcon(icon));
            group->addButton(button,cards?1:0);
            layout->addWidget(button);
        }
        pages->setCornerWidget(bar,Qt::TopRightCorner);
        const auto apply=[this,group](bool cards){
            cardMode=cards;
            group->button(cards?1:0)->setChecked(true);
            lobby->showCards(cards);runViews->showCards(cards);
        };
        apply(QSettings().value("workspace/cards",true).toBool());
        connect(group,&QButtonGroup::idClicked,this,[apply](int id){
            apply(id==1);
            QSettings().setValue("workspace/cards",id==1);
        });
    }
    void enable(){
        projects->setEnabled(!submitting);
        versions->setEnabled(!submitting);
        design->setEnabled(connected&&!selected().isEmpty());
        online->setEnabled(connected&&!submitting&&versions->currentIndex()>0);
        start->setEnabled(connected&&!submitting&&versions->count()>0);
        sim->setEnabled(connected&&!runId().isEmpty());
        display->setEnabled(sim->isEnabled());
        manager->setEnabled(connected&&!sharedRun());
    }
    void request(const QString& path, std::function<void(Json)> done, Json body={},int scope=-1){
        QNetworkRequest req(origin.resolved(QUrl("/api/v1"+path)));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        req.setTransferTimeout(6000);
        authorizeServiceSession(req);
        if(!session.isEmpty())req.setRawHeader("X-Client-Id",session.toUtf8());
        if(!body.isEmpty()){
            req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
            req.setRawHeader("Idempotency-Key",QUuid::createUuid().toByteArray(QUuid::WithoutBraces));
        }
        auto* reply=body.isEmpty()?net.get(req):net.post(req,QJsonDocument(body).toJson());
        connect(reply,&QNetworkReply::finished,this,[this,path,reply,done,scope]{
            reply->deleteLater();
            if(scope>=0&&scope!=revision)return;
            auto data=QJsonDocument::fromJson(reply->readAll()).object();
            if(reply->error()!=QNetworkReply::NoError){
                note->setText(data["message"].toString(reply->errorString()));
                if(path=="/runs"||path=="/lobby"){submitting=false;enable();}
                if(path=="/sessions"&&!report){
                    if(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==401){
                        bool ok=false;
                        auto key=QInputDialog::getText(this,"登录工作空间","个人访问令牌",QLineEdit::Password,{},&ok);
                        if(ok&&!key.trimmed().isEmpty()){qputenv("VSGRAYSIM_ACCESS_TOKEN",key.trimmed().toUtf8());login();}
                        else close();
                    }else QTimer::singleShot(2000,this,[this]{login();});
                }
                return;
            }
            done(data);
        });
    }
    void login(){
        session.clear();connected=false;enable();
        request("/sessions",[this](Json data){
            session=data["client_id"].toString();account=data["account"].toString();
            multiNode=data["lobby_nodes"].toArray().size()>1;
            remote=data["remote"].toBool() || multiNode;
            lobby->reset(data);
            feed.start(origin,session,true);
            request("/projects",[this](Json response){
                const QSignalBlocker block(projects);
                projects->clear();
                for(const auto& value:response["projects"].toArray()){
                    auto p=value.toObject();
                    projects->addItem(p["name"].toString()+"  ·  "+p["published_revision_id"].toString(),p);
                }
                choose();
            });
        },{{"client_kind","qt"}});
    }
    void choose(){
        ++revision;
        versions->clear();enable();
        auto p=selected();
        if(p.isEmpty()){description->setText("暂无场景工程");return;}
        description->setText(p["description"].toString());
        note->setText("读取工程版本…");
        const QString path="/projects/"+QUrl::toPercentEncoding(p["project_id"].toString())+"/layout";
        const QString query="?revision="+QUrl::toPercentEncoding(p["published_revision_id"].toString());
        request(path+query,[this,path,query](Json draft){
            versions->addItem("当前草稿 · v"+QString::number(draft["revision"].toInteger()),draft["revision"].toInteger());
            request(path+"-publications"+query,[this](Json result){
                for(const auto& entry:result["entries"].toArray()){
                    auto e=entry.toObject();
                    versions->addItem("发布版 v"+QString::number(e["layout_revision"].toInteger())+
                        " · "+e["snapshot_id"].toString().left(8),e["snapshot_id"].toString());
                }
                note->setText("创建后从暂停状态开始，可在主控中运行。");enable();
            },{},revision);
        },{},revision);
    }
    void launch(const QString& name,const QStringList& args){
        if(!QProcess::startDetached(QCoreApplication::applicationDirPath()+"/vsgraysim_"+name,args))
            status->setText("无法打开 "+name+"，请检查部署目录。");
    }
    void refresh(const Json& data){
        connected=true;
        lobby->frame(data);
        if(lobby->ready())pages->setTabVisible(0,lobby->hasScenarios());
        const auto list=data["runs"].toArray();
        auto id=runId();
        status->setText(QString("● 实时同步    %1    世界节点 %2    本节点实例 %3    排队 %4")
            .arg(account.isEmpty()?"本地单用户":account,data["scheduler"].toObject()["node"].toString())
            .arg(list.size()).arg(data["scheduler"].toObject()["waiting"].toArray().size()));
        const QSignalBlocker block(runs);
        runs->setRowCount(list.size());
        int row=0,selection=-1;
        static const QMap<QString,QString> labels{{"running","运行中"},{"paused","暂停"},{"loading","加载中"},
            {"queued","排队中"},{"waiting_for_leases","等待订阅"},{"stopped","已停止"},{"fault","异常"}};
        for(const auto& value:list){
            const auto r=value.toObject(),clock=r["clock"].toObject();
            const auto role=r["role"].toString();
            const bool guest=role=="pilot"||role=="observer";
            const auto state=r["state"].toString();
            const QStringList cells{r["run_id"].toString(),r["scenario_name"].toString(r["project_id"].toString()),r["published_revision_id"].toString(),
                (guest?(role=="pilot"?QString("操纵席 · "):QString("观察席 · ")):QString())+labels.value(state,state),clock["tick"].toString(),QString::number(clock["sim_time_s"].toDouble(),'f',3)};
            if(id==cells[0])selection=row;
            for(int col=0;col<cells.size();++col){
                if(!runs->item(row,col))runs->setItem(row,col,new QTableWidgetItem);
                runs->item(row,col)->setText(cells[col]);
                if(col==0)runs->item(row,col)->setData(Qt::UserRole,guest);
                runs->item(row,col)->setToolTip(r["error"].toString());
            }
            ++row;
        }
        if(row&&selection>=0&&runs->currentRow()!=selection)runs->selectRow(selection);
        if(row&&runs->currentRow()<0)runs->selectRow(0);
        enable();
        if(report&&!reported&&projects->count()&&versions->count()&&lobby->ready()){
            reported=true;
            // Let pending Qt layout requests complete after the last peer joined.
            QTimer::singleShot(120,this,[this,row]{
                const auto capture=qEnvironmentVariable("VSGRAYSIM_WORKSPACE_CAPTURE");
                if(!capture.isEmpty())grab().save(capture);
                const Json result{{"account",account},{"projects",projects->count()},{"versions",versions->count()},
                    {"lobby_nodes",lobby->online()},{"joined_worlds",lobby->joined()},{"cards",cardMode},{"instances",row},{"selected",runId()},{"feed","sse"}};
                QTextStream(stdout)<<QJsonDocument(result).toJson(QJsonDocument::Compact)<<Qt::endl;
                QApplication::quit();
            });
        }
    }
public:
    ~Workspace() override {delete lobby;}
    Workspace(){
        setWindowTitle("场景仿真平台 · 仿真大厅");
        resize(1240,760);
        setObjectName("workspace");
        setStyleSheet(QString::fromUtf8(workspaceStyle));
        net.setProxy(QNetworkProxy::NoProxy);
        auto* shell=new QVBoxLayout(this);
        shell->setContentsMargins(24,20,24,22);
        shell->setSpacing(14);
        auto* header=new QHBoxLayout;
        auto* title=new QLabel("仿真大厅");
        title->setObjectName("title");
        status->setObjectName("connection");
        for(auto* label:{status,note,description}){label->setTextFormat(Qt::PlainText);label->setWordWrap(true);}
        status->setWordWrap(false);
        status->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        header->addWidget(title);header->addWidget(status,1);
        shell->addLayout(header);
        shell->addWidget(pages,1);
        auto* shared=new QWidget;
        auto* worlds=new QVBoxLayout(shared);
        worlds->setContentsMargins(18,16,18,16);
        worlds->addWidget(lobby);
        auto* experiments=new QWidget;
        auto* layout=new QVBoxLayout(experiments);
        layout->setContentsMargins(18,16,18,16);layout->setSpacing(12);
        pages->addTab(shared,"共享世界");
        pages->addTab(experiments,"场景设计与本节点实例");
        start->setObjectName("primary");
        description->setObjectName("secondary");
        note->setObjectName("secondary");
        runs->verticalHeader()->setDefaultSectionSize(38);
        runs->setShowGrid(false);
        lobby->launchNative=[this](bool openDisplay,const QString& id,const QString& node){
            if(openDisplay)launch("control",{"--service-run="+id,"--service-url="+origin.toString()});
            else launch("sim_control",{"--service-run",id,origin.toString(),node});
        };
        auto* projectLabel=new QLabel("个人实验");
        projectLabel->setObjectName("section");
        layout->addWidget(projectLabel);
        auto* line=new QHBoxLayout;
        auto* reload=new QPushButton("刷新版本");
        connect(reload,&QPushButton::clicked,this,[this]{if(!submitting)choose();});
        line->addWidget(projects,2);line->addWidget(reload);line->addWidget(versions,2);line->addWidget(design);line->addWidget(online);line->addWidget(start);
        online->setToolTip("在版本列表中选择已发布版本，命名后共享到当前节点");
        connect(versions,&QComboBox::currentIndexChanged,this,[this]{enable();});
        connect(online,&QPushButton::clicked,this,[this]{
            const auto p=selected();
            const auto snapshot=versions->currentData().toString();
            bool ok=false;
            const auto name=QInputDialog::getText(this,"上线到仿真大厅",
                versions->currentText()+" · "+lobby->home()+" 节点用户可见并可加入。\n场景名称",
                QLineEdit::Normal,p["name"].toString(),&ok);
            if(!ok)return;
            submitting=true;enable();
            request("/lobby",[this](Json entry){
                submitting=false;enable();note->setText("已上线至 "+entry["host_node"].toString()+" · "+entry["name"].toString());
            },{{"name",name},{"project_id",p["project_id"]},{"published_revision_id",p["published_revision_id"]},
                {"layout_snapshot_id",snapshot}});
        });
        layout->addLayout(line);layout->addWidget(description);layout->addWidget(note);
        auto* label=new QLabel("本节点实例");
        label->setObjectName("section");
        layout->addWidget(label);
        runs->setObjectName("instanceList");
        runs->setHorizontalHeaderLabels({"实例","工程","版本","状态","世界步","仿真时间 (s)"});
        runs->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        runs->verticalHeader()->hide();runs->setAlternatingRowColors(true);
        runs->setSelectionBehavior(QAbstractItemView::SelectRows);
        runs->setSelectionMode(QAbstractItemView::SingleSelection);
        runs->setEditTriggers(QAbstractItemView::NoEditTriggers);
        layout->addWidget(runViews,1);
        setupViewSwitch();
        auto* buttons=new QHBoxLayout;
        buttons->addStretch();buttons->addWidget(manager);buttons->addWidget(sim);buttons->addWidget(display);
        layout->addLayout(buttons);
        connect(runs,&QTableWidget::currentCellChanged,this,[this]{enable();});
        connect(projects,&QComboBox::currentIndexChanged,this,[this]{choose();});
        connect(design,&QPushButton::clicked,this,[this]{
            if(multiNode){
                auto url=origin.resolved(QUrl("/design"));
                QUrlQuery q;q.addQueryItem("node",lobby->home());q.addQueryItem("project",selected()["project_id"].toString());
                q.addQueryItem("revision",selected()["published_revision_id"].toString());url.setQuery(q);
                QDesktopServices::openUrl(url);return;
            }
            launch("scene_designer",{"--collaborate",origin.toString(),"--project",selected()["project_id"].toString(),
                                     "--revision",selected()["published_revision_id"].toString()});
        });
        connect(manager,&QPushButton::clicked,this,[this]{
            if(multiNode)QDesktopServices::openUrl(origin.resolved(QUrl("/manager?run="+runId()+"&node="+QUrl::toPercentEncoding(lobby->home()))));
            else launch("task_manager",{"--run",runId()});
        });
        connect(sim,&QPushButton::clicked,this,[this]{
            launch("sim_control",{"--service-run",runId(),origin.toString(),lobby->home()});
        });
        connect(display,&QPushButton::clicked,this,[this]{
            if(remote||sharedRun())QDesktopServices::openUrl(origin.resolved(QUrl("/display?run="+runId()+"&node="+QUrl::toPercentEncoding(lobby->home()))));
            else launch("control",{"--service-run="+runId(),"--service-url="+origin.toString()});
        });
        connect(start,&QPushButton::clicked,this,[this]{
            auto p=selected();
            Json spec{{"project_id",p["project_id"]},{"published_revision_id",p["published_revision_id"]}};
            spec[versions->currentIndex()==0?"layout_revision":"layout_snapshot_id"]=QJsonValue::fromVariant(versions->currentData());
            submitting=true;enable();note->setText("正在提交…");
            request("/runs",[this](Json job){
                submitting=false;enable();note->setText("已提交 "+job["run_id"].toString()+"，请查看下方实例列表。");
            },spec);
        });
        feed.frame=[this](const Json& data){refresh(data);};
        feed.offline=[this](bool expired){
            connected=false;lobby->disconnected();enable();status->setText("连接中断，正在重连");
            if(expired)login();
        };
        if(report)QTimer::singleShot(12000,this,[]{QCoreApplication::exit(2);});
        if(origin.scheme()!="http"||(origin.host()!="localhost"&&origin.host()!="127.0.0.1")||!origin.userInfo().isEmpty()){
            note->setText("请使用本机服务或本机隧道地址");enable();return;
        }
        login();
    }
};
}
