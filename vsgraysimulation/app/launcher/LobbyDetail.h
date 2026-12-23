#pragma once
#include "LobbyCards.h"
#include <QComboBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <functional>

namespace vsgraysim::gui {
// Only consumes the account-scoped workspace stream. No extra world or measurement lease.
class LobbyDetail final : public QWidget {
    using Json=QJsonObject;
    QLabel *summary_=new QLabel,*gpu_=new QLabel;
    QTableWidget *seats_=new QTableWidget(0,2), *tasks_=new QTableWidget(0,4);
    LobbyViews *seatViews_=new LobbyViews(seats_,LobbySection::Seats),
               *taskViews_=new LobbyViews(tasks_,LobbySection::Tasks);
    QComboBox* actions_=new QComboBox;
    QPushButton* send_=new QPushButton("执行");
    QWidget* compute_=new QWidget;
    Json key_;
    static void append(QTableWidget* table,int row,const QStringList& text){
        if(table->rowCount()<=row)table->insertRow(row);
        for(int i=0;i<text.size();++i){
            if(!table->item(row,i))table->setItem(row,i,new QTableWidgetItem);
            auto* cell=table->item(row,i);
            if(cell->text()!=text[i]){cell->setText(text[i]);cell->setToolTip(text[i]);}
        }
    }
    void roster(const Json& w,const QString& account){
        const auto r=w["roster"].toObject();
        const bool owner=w["role"]=="owner";
        const auto next=r["successor"].toString();
        const auto people=r["people"].toArray();
        int row=0,assigned=0,asked=0;
        auto action=[&](QString title,QString op,QString who={},int id=0){
            actions_->addItem(title,Json{{"action",op},{"account",who},{op.endsWith("_equipment")?"equipment_id":"platform_id",id},
                {"expected_generation_id",w["generation_id"]},{"expected_revision",r["revision"]}});
        };
        actions_->clear();actions_->addItem("选择席位操作…");
        QMap<int,QString> names;
        for(auto person:people)if(person.toObject()["account"]==account){
            assigned=person.toObject()["platform_id"].toInt();asked=person.toObject()["request"].toInt();
        }
        for(auto station:r["stations"].toArray()){
            auto s=station.toObject();
            const int id=s["id"].toInt();
            const auto name=s["name"].toString();names[id]=name;
            QStringList devices;
            for(auto unit:s["equipment"].toArray())devices<<unit.toString();
            QString pilot=s["pilot"].toString();
            if(pilot.isEmpty())pilot="本机";
            append(seats_,row++,{name,(s["operable"].toBool()?pilot:QString("自动"))+" · "+devices.join(" / ")});
            seats_->item(row-1,0)->setData(Qt::UserRole,false);
            for(auto unit:s["devices"].toArray()){
                const auto device=unit.toObject();
                const auto operatorName=device["owner"].toString();
                const auto equipmentName=device["name"].toString();
                const auto eid=device["id"].toInt();
                const auto assigned=device["assigned"].toBool();
                append(seats_,row++,{equipmentName,(assigned?QString("装备席 · "):QString("随平台 · "))+operatorName});
                if(owner)for(auto person:people){
                    const auto candidate=person.toObject();
                    const auto member=candidate["account"].toString();
                    if(candidate["online"].toBool()&&member!=account&&member!=operatorName)
                        action(equipmentName+" → "+member,"assign_equipment",member,eid);
                }
                if(assigned&&(owner||account==operatorName))action("交还 · "+equipmentName,"return_equipment",{},eid);
            }
            if(!owner&&s["operable"].toBool()&&w["state"]!="fault"){
                if(assigned==id)action("释放 · "+name,"release");
                else if(asked==id)action("撤回申请 · "+name,"cancel");
                else if(!asked)action("申请接管 · "+name,"request",{},id);
            }
        }
        for(auto person:people){
            auto p=person.toObject();const auto who=p["account"].toString();
            const bool online=p["online"].toBool();
            const auto request=p["request"].toInt();
            QString role=who==r["owner"].toString()?"主控席":p["platform_id"].toInt()?"操纵席":p["operator"].toBool()?"装备席":"观察席";
            if(request)role+=" · 申请 "+names.value(request);
            if(!next.isEmpty()&&who==next)role+=" · 待接任";
            append(seats_,row++,{(who.isEmpty()?QString("本机"):who)+(online?" · 在线":" · 离线"),role});
            seats_->item(row-1,0)->setData(Qt::UserRole,true);
            if(!owner||who==account)continue;
            if(request){
                if(online)action("批准 "+who+" 接管 "+names.value(request),"approve",who,request);
                action("驳回 "+who+" 的申请","deny",who);
            }else if(p["platform_id"].toInt())action("收回 "+who+" 的席位","recall",who);
            if(next.isEmpty()&&online)action("移交主控给 "+who,"offer",who);
        }
        if(!next.isEmpty()){
            if(owner)action("撤回主控交接","withdraw");
            if(next==account){action("接受主控","accept");action("谢绝交接","withdraw");}
        }
        seats_->setRowCount(row);
        actions_->setEnabled(actions_->count()>1);
        summary_->setText(w["name"].toString()+"   ·   "+QString::number(people.size())+" 个成员"+
            (w["state"]=="fault"?(w["recoverable"].toBool()?"   ·   可在任务管理中恢复":"   ·   世界异常"):""));
    }
public:
    std::function<void(Json)> submit;
    void showCards(bool cards){seatViews_->showCards(cards);taskViews_->showCards(cards);}
    LobbyDetail(){
        hide();
        auto* layout=new QHBoxLayout(this);layout->setContentsMargins(0,0,0,0);
        auto* left=new QVBoxLayout;layout->addLayout(left,5);
        for(auto table:{seats_,tasks_}){
            table->verticalHeader()->hide();
            table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
            table->setEditTriggers(QAbstractItemView::NoEditTriggers);
            table->setAlternatingRowColors(true);table->setMinimumHeight(125);
        }
        seats_->setHorizontalHeaderLabels({"平台 / 成员","操纵人 · 装备 / 席位"});
        tasks_->setHorizontalHeaderLabels({"计算任务","节点 · 后端","状态","发布量 / 每秒"});
        for(auto label:{summary_,gpu_}){label->setTextFormat(Qt::PlainText);label->setWordWrap(true);}
        left->addWidget(summary_);left->addWidget(seatViews_,1);
        auto* buttons=new QHBoxLayout;buttons->addWidget(actions_,1);buttons->addWidget(send_);left->addLayout(buttons);
        auto* right=new QVBoxLayout(compute_);right->setContentsMargins(0,0,0,0);
        right->addWidget(gpu_);right->addWidget(taskViews_,1);layout->addWidget(compute_,6);
        layout->setSpacing(18);
        summary_->setObjectName("section");
        gpu_->setObjectName("secondary");
        gpu_->setMinimumHeight(46);
        summary_->setMinimumHeight(46);
        gpu_->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);
        for(auto table:{seats_,tasks_}){
            table->setShowGrid(false);
            table->verticalHeader()->setDefaultSectionSize(32);
            table->setSelectionBehavior(QAbstractItemView::SelectRows);
        }
        seats_->setObjectName("seatList");
        tasks_->setObjectName("taskList");
        tasks_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
        tasks_->horizontalHeader()->setSectionResizeMode(3,QHeaderView::ResizeToContents);
        send_->setEnabled(false);
        connect(actions_,&QComboBox::currentIndexChanged,this,[this](int i){send_->setEnabled(i>0);});
        connect(send_,&QPushButton::clicked,this,[this]{
            auto command=actions_->currentData().toJsonObject();
            if(!command.isEmpty())submit(command);
            actions_->setCurrentIndex(0);
        });
    }
    void refresh(const Json& w,const QString& account,const Json& scheduler){
        if(!w.contains("roster")){hide();key_={};return;}
        show();
        Json key{{"roster",w["roster"]},{"generation",w["generation_id"]},{"phase",w["state"]},{"recoverable",w["recoverable"]}};
        if(key!=key_){key_=key;roster(w,account);}
        compute_->setVisible(w["role"]=="owner");
        if(w["role"]!="owner"){tasks_->setRowCount(0);return;}
        const auto metric=[](QJsonValue v,QString unit){return v.isDouble()?QString::number(v.toDouble(),'f',1)+unit:QString("—");};
        auto stats=QString("%1   GPU %2   可用显存 %3   周期 P95 %4").arg(w["node"].toString(),
            metric(scheduler["gpu_busy_pct"],"%"),metric(scheduler["gpu_free_mib"]," MiB"),metric(w["simulation_cycle_p95_ms"]," ms"));
        QStringList nodes;
        for(auto v:scheduler["cluster"].toObject()["nodes"].toArray()){
            const auto n=v.toObject();
            nodes<<n["id"].toString()+" · GPU "+metric(n["gpu_pct"],"%")+" · "+QString::number(n["active"].toInt())+"/"+QString::number(n["slots"].toInt());
        }
        const auto pin=w["recovery_tick"];
        const auto recovery=w["durable"].toBool()&&pin.isDouble()
            ?QString("检查点  第 %1 步").arg(pin.toInteger()):QString("尚无持久检查点");
        gpu_->setText(stats+"\n"+recovery+(w["recovered"].toBool()?"  ·  已恢复":"")+
            (nodes.isEmpty()?QString{}:"   /   "+nodes.join("　")));
        gpu_->setToolTip(nodes.join("\n"));
        static const QMap<QString,QString> states{{"paused","暂停"},{"waiting_lease","等待订阅"},{"running","运行中"},
            {"queued","排队中"},{"idle","空闲"},{"ready","就绪"},{"enabled","工作中"},{"fault","异常"},{"off","断电"},{"recovering","恢复中"}};
        int row=0;
        for(auto v:w["compute"].toArray()){
            auto t=v.toObject();
            auto node=t["remote"].toBool()?t["node"].toString():w["node"].toString();
            auto state=t["state"].toString();
            append(tasks_,row++,{t["name"].toString("世界时钟"),(node.isEmpty()?QString("待分配"):node)+" · "+t["backend"].toString().section(" / ",0,0),
                states.value(state,state),QString::number(t["published"].toInteger())+" / "+metric(t["published_per_s"],"")});
        }
        tasks_->setRowCount(row);
    }
};
}
