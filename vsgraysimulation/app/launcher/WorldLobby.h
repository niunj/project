#pragma once
#include "MonitorFeed.h"
#include "LobbyDetail.h"
#include "ServiceSession.h"
#include <QDesktopServices>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QUrlQuery>
#include <QUuid>
#include <QVBoxLayout>
#include <map>
#include <memory>

namespace vsgraysim::gui {
// A peer owns a separate service session. Local run IDs may collide on
// different nodes; never look up a world or send a command by run ID alone.
class WorldLobby final : public QWidget {
    using Json=QJsonObject;
    struct Peer {
        QString session;
        QJsonArray worlds;
        Json scheduler;
        std::unique_ptr<MonitorFeed> feed;
        bool online=false,remote=true;
    };
    std::map<QString,Peer> peers_;
    QNetworkAccessManager& net_;
    QUrl origin_;
    QString home_,account_;
    int epoch_=0;
    QTableWidget* table_=new QTableWidget(0,6);
    LobbyViews* views_=new LobbyViews(table_,LobbySection::Worlds);
    LobbyDetail* detail_=new LobbyDetail;
    QLabel* info_=new QLabel;
    QLabel* message_=new QLabel;
    QPushButton *rename_=new QPushButton("改名"),*offline_=new QPushButton("下线");
    QPushButton *join_=new QPushButton("启动共享世界"), *leave_=new QPushButton("退出协作"),
                *manage_=new QPushButton("任务管理"),*observe_=new QPushButton("三维主控"),*display_=new QPushButton("装备显控");

    Json current()const {
        auto* cell=table_->item(table_->currentRow(),0);
        return cell?cell->data(Qt::UserRole).toJsonObject():Json{};
    }
    void controls(){
        const auto w=current();
        const bool joined=w.contains("run_id");
        rename_->setVisible(w["can_manage"].toBool());
        offline_->setVisible(w["can_manage"].toBool());
        join_->setVisible(!joined && !w["restricted"].toBool());
        join_->setEnabled(w.contains("scenario_id"));
        join_->setText(w["state"]=="idle"?"启动共享世界":"加入观察席");
        leave_->setVisible(joined && w["role"]!="owner");
        manage_->setVisible(joined && w["role"]=="owner");
        detail_->refresh(w,account_,joined?peers_.at(w["node"].toString()).scheduler:Json{});
        const auto state=w["state"].toString();
        const bool ready=joined && (state=="running"||state=="paused"||state=="waiting_for_leases");
        observe_->setEnabled(ready);
        display_->setEnabled(ready);
    }
    void draw(){
        const auto selected=current();
        int row=0,match=-1;
        const QSignalBlocker block(table_);
        const QMap<QString,QString> states{{"restricted","仅管理"},{"idle","未启动"},{"paused","暂停"},{"running","运行中"},
            {"loading","加载中"},{"fault","异常"},{"queued","排队中"},{"waiting_for_leases","等待订阅"}};
        const QMap<QString,QString> roles{{"owner","主控席"},{"pilot","操纵席"},{"operator","装备席"},{"observer","观察席"},{"available","可加入"}};
        for(const auto& [node,peer]:peers_){
            const auto rows=peer.online?peer.worlds:QJsonArray{Json{{"name","节点重连中"}}};
            for(auto it:rows){
                auto w=it.toObject();
                w["node"]=node;
                const auto air=w.contains("sample")?w["sample"].toObject():w["environment"].toObject()["weather"].toObject()["initial"].toObject();
                const auto env=air.isEmpty()?QString{}:QString("%1 °C   %2 m/s%3").arg(air["temperature_k"].toDouble()-273.15,0,'f',1).arg(air["wind_speed_mps"].toDouble(),0,'f',1).arg(air["snow_water_mm_h"].toDouble()>0?"   雪":air["rain_mm_h"].toDouble()>0?"   雨":"");
                const auto s=w["state"].toString();
                const auto assigned=w["platform_name"].toString();
                const auto role=roles.value(w["role"].toString(),"—");
                const auto by=w.contains("publisher")?QString(" · %1").arg(w["publisher"].toString().isEmpty()?"本机":w["publisher"].toString()):QString{};
                const QStringList cells{w["name"].toString()+by,node,env,states.value(s,s),
                    w.contains("seconds")?QString::number(w["seconds"].toDouble(),'f',2)+" s":"—",
                    assigned.isEmpty()?role:role+" · "+assigned};
                if(row==table_->rowCount())table_->insertRow(row);
                for(int c=0;c<cells.size();++c){
                    if(!table_->item(row,c))table_->setItem(row,c,new QTableWidgetItem);
                    table_->item(row,c)->setText(cells[c]);
                    table_->item(row,c)->setToolTip(cells[c]);
                }
                table_->item(row,0)->setData(Qt::UserRole,w);
                if(selected["node"]==node && selected["scenario_id"]==w["scenario_id"])match=row;
                ++row;
            }
        }
        table_->setRowCount(row);
        if(row && match<0 && !selected.contains("scenario_id"))match=0;
        if(match<0)table_->setCurrentCell(-1,-1);
        else if(table_->currentRow()!=match)table_->selectRow(match);
        info_->setText(QString("共享场景    %1 / %2 节点在线    ·    已加入 %3 个世界").arg(online()).arg(peers_.size()).arg(joined()));
        setVisible(row>0);
        controls();
    }
    void updateNode(const QString& node,const Json& data){
        if(!peers_.count(node)||data["account"].toString()!=account_ ||
           data["scheduler"].toObject()["node"].toString()!=node)return;
        auto& peer=peers_.at(node);
        peer.online=true;
        peer.worlds=data["scenarios"].toArray();
        peer.scheduler=data["scheduler"].toObject();
        draw();
    }
    void openPeer(const QString& node){
        QNetworkRequest request(origin_.resolved(QUrl("/api/v1/sessions")));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        authorizeServiceSession(request);
        request.setRawHeader("X-World-Node",node.toUtf8());
        request.setTransferTimeout(5000);
        request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        auto* reply=net_.post(request,R"({"client_kind":"qt"})");
        connect(reply,&QNetworkReply::finished,this,[this,node,reply,epoch=epoch_]{
            reply->deleteLater();
            if(epoch!=epoch_)return;
            const auto json=QJsonDocument::fromJson(reply->readAll()).object();
            if(reply->error()!=QNetworkReply::NoError || json["account"].toString()!=account_ ||
               json["node"].toString()!=node || json["client_id"].toString().isEmpty()){
                QTimer::singleShot(3000,this,[this,epoch,node]{if(epoch==epoch_)openPeer(node);});
                return;
            }
            auto& p=peers_.at(node);
            p.session=json["client_id"].toString();
            p.remote=true;
            p.feed=std::make_unique<MonitorFeed>(net_);
            p.feed->frame=[this,node](const Json& data){updateNode(node,data);};
            p.feed->offline=[this,node](bool expired){
                peers_.at(node).online=false;
                draw();
                if(expired)openPeer(node);
            };
            p.feed->start(origin_,p.session,true);
        });
    }
    void editListing(bool offline){
        const auto w=current();
        const auto epoch=epoch_;
        if(!w["can_manage"].toBool())return;
        const auto label=w["name"].toString();
        Json data{{"expected_revision",w["listing_revision"]}};
        if(offline){
            if(QMessageBox::question(this,"下线场景","下线「"+label+"」后不可再从大厅加入。已运行的仿真和原发布版会保留。",
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        }else{
            bool ok=false;
            data["name"]=QInputDialog::getText(this,"修改大厅名称","场景名称",QLineEdit::Normal,label,&ok);
            if(!ok)return;
        }
        const auto node=w["node"].toString();
        if(epoch!=epoch_||!peers_.count(node)||!peers_.at(node).online)return;
        const auto path="/api/v1/lobby/"+w["scenario_id"].toString()+(offline?"/offline":"/rename");
        QNetworkRequest request(origin_.resolved(QUrl(path)));
        request.setTransferTimeout(6000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        request.setRawHeader("X-Client-Id",peers_.at(node).session.toUtf8());
        auto* reply=net_.post(request,QJsonDocument(data).toJson());
        connect(reply,&QNetworkReply::finished,this,[this,reply,epoch,offline,label]{
            reply->deleteLater();
            if(epoch!=epoch_)return;
            const auto result=QJsonDocument::fromJson(reply->readAll()).object();
            message_->setText(reply->error()?result["message"].toString(reply->errorString()):
                offline?label+" 已下线":"已改名为 "+result["name"].toString());
        });
    }
    void submit(bool leave,Json body={}){
        const auto w=current();
        if(!w.contains("scenario_id"))return;
        const bool coordination=!body.isEmpty();
        const auto path=coordination?"/runs/"+w["run_id"].toString()+"/coordination":leave?"/runs/"+w["run_id"].toString()+"/leave":"/lobby/"+w["scenario_id"].toString()+"/join";
        QNetworkRequest request(origin_.resolved(QUrl("/api/v1"+path)));
        request.setTransferTimeout(6000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        request.setRawHeader("Idempotency-Key",QUuid::createUuid().toByteArray(QUuid::WithoutBraces));
        request.setRawHeader("X-Client-Id",peers_.at(w["node"].toString()).session.toUtf8());
        if(leave)body["expected_generation_id"]=w["generation_id"];
        auto* reply=net_.post(request,QJsonDocument(body).toJson());
        connect(reply,&QNetworkReply::finished,this,[this,w,leave,coordination,reply,epoch=epoch_]{
            reply->deleteLater();
            if(epoch!=epoch_)return;
            const auto data=QJsonDocument::fromJson(reply->readAll()).object();
            message_->setText(w["name"].toString()+" · "+(reply->error()?data["message"].toString(reply->errorString()):
                leave?QString("已退出"):coordination?QString("席位操作已确认"):QString("已提交，等待同步")));
        });
    }
    void open(const QString& page){
        const auto w=current();
        if(!w.contains("run_id"))return;
        auto node=w["node"].toString();
        const auto id=w["run_id"].toString();
        if(page=="/simulation"||(page=="/display"&&peers_.size()==1&&!peers_.at(node).remote&&w["role"]=="owner")){
            launchNative(page=="/display",id,node);return;
        }
        auto url=origin_.resolved(QUrl(page));
        QUrlQuery q;q.addQueryItem("run",id);q.addQueryItem("node",node);url.setQuery(q);
        if(!QDesktopServices::openUrl(url))message_->setText("浏览器启动失败");
    }
public:
    std::function<void(bool,const QString&,const QString&)> launchNative;
    void showCards(bool cards){views_->showCards(cards);detail_->showCards(cards);}
    QString home()const{return home_;}
    bool hasScenarios()const{return table_->rowCount()>0;}
    int online()const{int count=0;for(const auto& [_,p]:peers_)count+=p.online;return count;}
    int joined()const{int count=0;for(const auto& [_,p]:peers_)if(p.online)for(auto w:p.worlds)count+=w.toObject().contains("run_id");return count;}
    bool ready()const{return !peers_.empty() && size_t(online())==peers_.size();}
    void reset(const Json& session){
        ++epoch_;peers_.clear();
        home_=session["node"].toString("local");account_=session["account"].toString();
        auto& p=peers_[home_];p.session=session["client_id"].toString();p.remote=session["remote"].toBool();
        for(auto v:session["lobby_nodes"].toArray()){
            const auto node=v.toString();
            if(node!=home_ && peers_.try_emplace(node).second)openPeer(node);
        }
        draw();
    }
    void frame(const Json& data){updateNode(home_,data);}
    void disconnected(){if(peers_.count(home_)){peers_.at(home_).online=false;draw();}}
    WorldLobby(QNetworkAccessManager& net,QUrl origin):net_(net),origin_(std::move(origin)){
        hide();
        auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,5);
        layout->setSpacing(14);
        info_->setObjectName("section");
        join_->setObjectName("primary");
        observe_->setObjectName("primary");
        message_->setObjectName("secondary");
        table_->setShowGrid(false);
        table_->verticalHeader()->setDefaultSectionSize(38);
        layout->addWidget(info_);
        table_->setHorizontalHeaderLabels({"场景","服务节点","温度 · 风速","状态","仿真时间","我的席位"});
        table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        for(int col:{1,3,4})table_->horizontalHeader()->setSectionResizeMode(col,QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setMinimumSectionSize(110);
        table_->verticalHeader()->hide();table_->setSelectionBehavior(QAbstractItemView::SelectRows);
        table_->setSelectionMode(QAbstractItemView::SingleSelection);table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->setMinimumHeight(124);table_->setAlternatingRowColors(true);
        table_->setObjectName("worldList");
        layout->addWidget(views_,2);
        detail_->submit=[this](Json body){submit(false,body);};
        layout->addWidget(detail_,4);
        auto* line=new QHBoxLayout;
        message_->setTextFormat(Qt::PlainText);line->addWidget(message_,1);
        for(auto b:{rename_,offline_,join_,manage_,observe_,display_,leave_})line->addWidget(b);
        layout->addLayout(line);
        connect(table_,&QTableWidget::currentCellChanged,this,[this]{controls();});
        connect(rename_,&QPushButton::clicked,this,[this]{editListing(false);});
        connect(offline_,&QPushButton::clicked,this,[this]{editListing(true);});
        connect(join_,&QPushButton::clicked,this,[this]{submit(false);});
        connect(leave_,&QPushButton::clicked,this,[this]{submit(true);});
        connect(manage_,&QPushButton::clicked,this,[this]{open("/manager");});
        connect(observe_,&QPushButton::clicked,this,[this]{open("/simulation");});
        connect(display_,&QPushButton::clicked,this,[this]{open("/display");});
    }
};
}
