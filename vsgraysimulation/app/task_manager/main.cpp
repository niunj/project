#include "../../gui/ServiceSession.h"
#include "../../gui/MonitorFeed.h"
#include <QLineEdit>
#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QProcess>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QTextStream>
#include <utility>
#include <QUuid>
#include <QVBoxLayout>
#include <functional>

using Object=QJsonObject;
class Manager final : public QWidget {
    QNetworkAccessManager net;
    QUrl origin{qEnvironmentVariable("VSGRAYSIM_SERVICE_URL","http://127.0.0.1:8765")};
    vsgraysim::gui::MonitorFeed feed{net};
    QString session,job,lease,initialRun;
    QLabel *health=new QLabel,*detail=new QLabel;
    QLineEdit* filter=new QLineEdit;
    bool online=false;
    void inspect(){
        const auto row=tasks->currentRow();
        const auto list=selected()["tasks"].toArray();
        const auto task=list.at(row).toObject();
        if(task.isEmpty()||tasks->isRowHidden(row)){detail->clear();return;}
        QStringList deps,downstream;
        for(const auto& dep:task["depends_on"].toArray())deps<<dep.toString();
        if(task["type"]=="measurement_worker")deps<<"stage.publication";
        if(task.contains("worker_slot"))deps<<"worker."+QString::number(task["worker_slot"].toInt());
        for(const auto& value:list){
            const auto t=value.toObject();
            if(t["depends_on"].toArray().contains(task["id"])||
               (t.contains("worker_slot")&&task["id"].toString()=="worker."+QString::number(t["worker_slot"].toInt())))
                downstream<<t["name"].toString(t["id"].toString());
        }
        auto line=task["id"].toString();
        if(!deps.empty())line+="    依赖 "+deps.join("、");
        if(!downstream.empty())line+="    下游 "+downstream.join("、");
        if(task["snapshot_bytes"].toDouble()>0)
            line+=QString("    几何 %1 MiB    回传 %2 MiB    初始化 %3 ms")
                .arg(task["snapshot_bytes"].toDouble()/1048576,0,'f',2)
                .arg(task["result_bytes"].toDouble()/1048576,0,'f',2)
                .arg(task["initialization_ms"].toDouble(),0,'f',1);
        if(!task["last_error"].toString().isEmpty())line+="    最近异常 "+task["last_error"].toString();
        detail->setText(line);
    }
    QLabel *header=new QLabel, *info=new QLabel, *notice=new QLabel;
    QComboBox* runs=new QComboBox;
    QComboBox* equipment=new QComboBox;
    QWidget* taskBar=new QWidget;
    QLabel* taskDetail=new QLabel;
    QTableWidget* tasks=new QTableWidget(0,9);
    QWidget *buttons=new QWidget;
    QList<QPushButton*> actions;
    QJsonArray latest;
    const bool reportOnce=QCoreApplication::arguments().contains("--report-once");
    bool busy=false, polling=false, managed=false, remote=false;
    using Callback=std::function<void(Object)>;
    void call(QString path, QByteArray method, Object body, Callback done) {
        QNetworkRequest req(origin.resolved(QUrl("/api/v1"+path)));
        req.setTransferTimeout(6000);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        vsgraysim::gui::authorizeServiceSession(req);
        if(!session.isEmpty()) req.setRawHeader("X-Client-Id",session.toUtf8());
        if(method=="POST"){
            req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
            req.setRawHeader("Idempotency-Key",QUuid::createUuid().toByteArray(QUuid::WithoutBraces));
        }
        auto* reply=net.sendCustomRequest(req,method,method=="POST"?QJsonDocument(body).toJson():QByteArray{});
        connect(reply,&QNetworkReply::finished,this,[this,reply,done,method]{
            reply->deleteLater();
            const auto data=QJsonDocument::fromJson(reply->readAll()).object();
            if(method=="DELETE")return;
            if(reply->error()!=QNetworkReply::NoError){
                if(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==401)session.clear();
                notice->setText(data["message"].toString(reply->errorString()));
                polling=false;
                if(busy&&(!job.isEmpty()||method=="POST"))finish();
                return;
            }
            done(data);
        });
    }
    Object selected() const { return latest.at(runs->currentIndex()).toObject(); }
    void describeTask(){
        const auto list=selected()["tasks"].toArray();
        taskDetail->clear();
        for(const auto& v:list){
            const auto t=v.toObject();
            if(!t.contains("policy")||t["equipment_id"].toInteger()!=equipment->currentData().toLongLong())continue;
            QStringList sources;
            for(const auto& src:t["consumers"].toArray())sources<<src.toString();
            auto text=QString("显控订阅 %1    后台需求 %2    分组故障 %3")
                .arg(t["subscribed"].toBool()?"有":"无",sources.isEmpty()?"无":sources.join("、"))
                .arg(t["failures"].toInteger());
            if(!t["last_error"].toString().isEmpty())text+="    最近异常 "+t["last_error"].toString();
            taskDetail->setText(text);
            break;
        }
    }
    void redraw(){
        const auto r=selected(), clock=r["clock"].toObject();
        const auto pipeline=r["measurement_pipeline"].toObject();
        info->setText(r.isEmpty()?"请在场景设计器或仿真主控中创建运行实例":
          QString("仿真时间 %1 s    第 %2 步    推进间隔 P95 %3 ms    测量排队 %4")
            .arg(clock["sim_time_s"].toDouble(),0,'f',3).arg(clock["tick"].toString())
            .arg(r.contains("wall_interval_p95_ms")?QString::number(r["wall_interval_p95_ms"].toDouble(),'f',2):"—")
            .arg(pipeline.contains("pending")?QString::number(pipeline["pending"].toInt()):"—"));
        if(r.contains("simulation_cycle_p95_ms"))
            info->setText(info->text()+QString("    计算 P95 %1 ms").arg(r["simulation_cycle_p95_ms"].toDouble(),0,'f',2));
        if(pipeline.contains("truth_ticks"))info->setText(info->text()+
            QString("    累计处理步 / 批次 %1 / %2    待合批 %3    在用进程 / 分组 %4 / %5")
                .arg(pipeline["truth_ticks"].toInteger()).arg(pipeline["rpc_batches"].toInteger())
                .arg(pipeline["staged_ticks"].toInt()).arg(pipeline["active_workers"].toInt()).arg(pipeline["worker_count"].toInt()));
        runs->setEnabled(!busy);
        buttons->setEnabled(online&&!busy&&!r.isEmpty()&&!session.isEmpty());
        for(auto* button:actions){
            const auto op=button->objectName(), state=r["state"].toString();
            button->setEnabled(op=="recover"?(managed&&r["recoverable"].toBool()):
                (managed||op=="display") &&
                r["initialized"].toBool() && state!="stopped" && state!="fault" &&
                (op!="step"||state=="paused") && (op!="play"||state!="running") &&
                (op!="pause"||state=="running"));
        }
        const auto list=r["tasks"].toArray();
        const QSignalBlocker block(equipment);
        const auto old=equipment->currentData();
        QStringList labels;
        QList<qint64> ids;
        for(const auto& v:list){
            auto t=v.toObject();
            if(t.contains("policy")){labels<<t["name"].toString();ids<<t["equipment_id"].toInteger();}
        }
        if(equipment->property("ids").toList()!=QVariant::fromValue(ids).toList()||
           equipment->property("labels").toStringList()!=labels){
            equipment->clear();
            for(int i=0;i<ids.size();++i)equipment->addItem(labels[i],ids[i]);
            equipment->setProperty("ids",QVariant::fromValue(ids));
            equipment->setProperty("labels",labels);
            if(equipment->findData(old)>=0)equipment->setCurrentIndex(equipment->findData(old));
        }
        taskBar->setVisible(managed&&!ids.empty());
        taskBar->setEnabled(online&&!busy&&r["initialized"].toBool()&&r["state"]!="stopped"&&r["state"]!="fault");
        taskDetail->setVisible(managed&&!ids.empty());
        describeTask();
        const QSignalBlocker guard(tasks);
        tasks->setRowCount(list.size());
        int row=0;
        for(const auto& value:list){
            const auto t=value.toObject();
            const auto query=filter->text().trimmed();
            tasks->setRowHidden(row,!query.isEmpty()&&!(t["name"].toString()+" "+t["id"].toString()+" "+
                t["type"].toString()+" "+t["node"].toString()).contains(query,Qt::CaseInsensitive));
            int col=0;
            auto mode=t["mode"].toString("—");
            if(mode=="lfm")mode="线性调频";
            if(mode=="phase_code")mode="二相编码";
            if(mode=="impulse")mode="等效脉冲";
            if(t.contains("bandwidth_hz"))mode+=" · "+QString::number(t["bandwidth_hz"].toDouble()/1e6)+" MHz";
            if(t.contains("peak_lanes"))mode=t["peak_lanes"].toInt()?QString("峰值 %1 路").arg(t["peak_lanes"].toInt()):"暂无工作项";
            if(t.contains("policy"))mode+=" · "+QString(t["policy"]=="auto"?"按需":t["policy"]=="stopped"?"停用":"持续运行");
            if(t.contains("skipped_steps")&&t["failures"].toInteger())mode+=QString(" · 故障 %1 · 跳过 %2 步").arg(t["failures"].toInteger()).arg(t["skipped_steps"].toInteger());
            auto pid=t["pid"].toInt()?QString::number(t["pid"].toInt()):QString("待启动");
            if(t.contains("worker_slot"))pid=QString("组 %1 · %2").arg(t["worker_slot"].toInt()+1).arg(pid);
            if(t.contains("worker_slot") && t["remote"].toBool() && !t["node"].toString().isEmpty())
                pid=t["node"].toString()+" · "+pid;
            const QStringList fields{t["name"].toString(t["id"].toString()),t["type"].toString(),mode,t["state"].toString(),
                pid,
                t.contains("period_seconds")?QString::number(1000*t["period_seconds"].toDouble(),'g',5):"—",
                t.contains("p95_ms")?QString::number(t["p95_ms"].toDouble(),'f',3):"—",
                QString::number(t["published"].toInteger()),
                t.contains("published_per_s")?QString::number(t["published_per_s"].toDouble(),'f',2):"—"};
            for(const auto& field:fields){
                if(!tasks->item(row,col))tasks->setItem(row,col,new QTableWidgetItem);
                tasks->item(row,col)->setToolTip(t["backend"].toString());
                tasks->item(row,col++)->setText(field);
            }
            ++row;
        }
    }
    void finish(){
        job.clear();busy=false;
        const auto old=std::exchange(lease,QString{});
        if(!old.isEmpty()&&!session.isEmpty())call("/leases/"+old,"DELETE",{},[](Object){});
        redraw();
    }
    void poll(){
        if(polling||(!session.isEmpty()&&job.isEmpty()))return;
        if(busy && job.isEmpty())return;
        polling=true;
        if(session.isEmpty()){
            call("/sessions","POST",{{"client_kind","qt"}},[this](Object o){
                session=o["client_id"].toString();managed=!o["account"].toString().isEmpty();remote=o["remote"].toBool();polling=false;notice->clear();feed.start(origin,session);
            });return;
        }
        if(!job.isEmpty()){
            call("/jobs/"+job,"GET",{},[this](Object j){
                polling=false;
                if(j["state"]=="pending")return;
                notice->setText(j["state"]=="succeeded"?"后台已确认":j["error"].toString());finish();
            });return;
        }
        polling=false;
    }
    void snapshot(const Object& o){
            online=true;
            if(busy&&!job.isEmpty()&&!polling){
                for(const auto& value:o["runs"].toArray()){
                    const auto ack=value.toObject()["last_ack"].toObject();
                    if(ack["job_id"].toString()!=job)continue;
                    notice->setText(ack["state"]=="succeeded"?"后台已确认":ack["error"].toString());
                    finish();
                    break;
                }
            }
            if (busy||session.isEmpty())return;
            const auto id=initialRun.isEmpty()?runs->currentData().toString():std::exchange(initialRun,QString{});

            const auto scheduler=o["scheduler"].toObject();
            const auto cluster=scheduler["cluster"].toObject();
            QString fleet;
            QStringList hints;
            if(cluster["enabled"].toBool()){
                const auto nodes=cluster["nodes"].toArray();
                int active=0,capacity=0;
                for(const auto& item:nodes){
                    const auto n=item.toObject();
                    active+=n["active"].toInt();
                    capacity+=n["slots"].toInt();
                    auto hint=QString("%1 · %2/%3 · 心跳 %4 ms").arg(n["id"].toString())
                        .arg(n["active"].toInt()).arg(n["slots"].toInt()).arg(n["heartbeat_ms"].toInt());
                    if(n["draining"].toBool())hint+=" · 维护中";
                    hint+=QString(" · 累计 %1 项").arg(n["assigned"].toInt());
                    if(n.contains("cpu_pct"))hint+=QString(" · CPU %1%").arg(n["cpu_pct"].toInt());
                    if(n.contains("gpu_pct"))hint+=QString(" · GPU %1% · 可用显存 %2 GiB")
                        .arg(n["gpu_pct"].toInt()).arg(n["gpu_free_mib"].toDouble()/1024,0,'f',1);
                    hints<<hint;
                }
                fleet=cluster["online"].toBool()?QString(" · 装备节点 %1 · 使用 %2/%3 · 排队 %4")
                    .arg(nodes.size()).arg(active).arg(capacity).arg(cluster["queued"].toInt()):QString(" · 装备调度离线");
            }
            header->setToolTip(hints.join("\n"));
            const auto resources=scheduler["resources"].toObject();
            auto metric=[&](const char* key,double unit=1.) {
                const auto v=resources[key].toDouble(-1.);
                return v>=0&&v<1e10?QString::number(v/unit,'f',1):QString("—");
            };
            health->setText(QString("● 实时同步    CPU %1 %    GPU %2 %    可用内存 %3 GiB    可用显存 %4 GiB    我的排队实例 %5")
                .arg(metric("cpu_busy_pct"),metric("gpu_busy_pct"),metric("ram_available_mib",1024),metric("gpu_free_mib",1024))
                .arg(scheduler["waiting"].toArray().size())+(hints.isEmpty()?QString():"\n"+hints.join("     ")));
            header->setText("仿真任务管理  /  "+o["account"].toString()+"    ·    世界节点 "+scheduler["node"].toString()+fleet);
            const QSignalBlocker block(runs);
            if(runs->view()->isVisible())return;
            latest=o["runs"].toArray();runs->clear();
            for(const auto& v:latest){
                const auto r=v.toObject();
                runs->addItem(r["run_id"].toString()+"  ·  "+r["project_id"].toString()+"  /  "+r["state"].toString(),r["run_id"].toString());
            }
            if(runs->findData(id)>=0)runs->setCurrentIndex(runs->findData(id));
            redraw();inspect();
            if(reportOnce) {
                QJsonArray displayed;
                for(int row=0;row<tasks->rowCount();++row) displayed.append(tasks->item(row,0)->text());
                QJsonArray controlled;
                for(int i=0;i<equipment->count();++i)controlled.append(equipment->itemText(i));
                const Object report{{"feed","sse"},{"health",health->text()},{"equipment_controls",controlled},{"header",header->text()},{"summary",info->text()},
                    {"selected",runs->currentData().toString()},{"tasks",displayed}};
                QTextStream(stdout)<<QJsonDocument(report).toJson(QJsonDocument::Compact)<<Qt::endl;
                QCoreApplication::quit();
            }
    }
    void act(QString op,QString action={}){
        const auto run=selected();
        if(!online||busy||run.isEmpty())return;
        const auto id=run["run_id"].toString();
        if(op=="display"){
            if(remote){
                if(!QDesktopServices::openUrl(origin.resolved(QUrl("/display?run="+id)))) notice->setText("无法打开浏览器显控");
                return;
            }
            if(!QProcess::startDetached(QCoreApplication::applicationDirPath()+"/vsgraysim_control",
                  {"--service-run="+id,"--service-url="+origin.toString()}))notice->setText("无法启动显控");
            return;
        }
        if(op=="stop"&&QMessageBox::question(this,"停止仿真","保存检查点并停止 "+id+"？")!=QMessageBox::Yes)return;
        if(action=="stop"&&QMessageBox::question(this,"停用装备","停用所选装备的全部采样？其他任务将继续运行。")!=QMessageBox::Yes)return;
        const auto device=equipment->currentData().toLongLong();
        busy=true;redraw();notice->setText("等待后台确认…");
        const auto path="/runs/"+id;
        call(path+"/leases","POST",{{"kind","run_control"},{"expected_generation_id",run["generation_id"]}},
            [this,op,path,run,action,device](Object o){
                lease=o["lease_id"].toString();
                Object cmd{{"control_lease_id",lease},{"expected_generation_id",run["generation_id"]},
                    {"command",op},{"expected_tick",run["clock"].toObject()["tick"]}};
                if(!action.isEmpty()){cmd["equipment_id"]=device;cmd["action"]=action;}
                call(path+"/commands","POST",cmd,
                    [this](Object result){job=result["job_id"].toString();});
            });
    }
public:
    Manager(){
        net.setProxy(QNetworkProxy::NoProxy);
        setWindowTitle("仿真任务管理");resize(1300,810);
        const auto args=QCoreApplication::arguments();
        if(args.contains("--run"))initialRun=args.value(args.indexOf("--run")+1);
        feed.frame=[this](const Object& o){snapshot(o);};
        feed.offline=[this](bool expired){
            online=false;
            health->setText("连接中断，正在重新连接");
            if(expired)session.clear();
            buttons->setEnabled(false);taskBar->setEnabled(false);
        };
        auto* layout=new QVBoxLayout(this);layout->setContentsMargins(22,22,22,22);layout->setSpacing(14);
        header->setStyleSheet("font-size:21px;font-weight:600");header->setText("仿真任务管理");
        for(auto* label:{header,info,notice}) label->setTextFormat(Qt::PlainText);
        for(auto* l:{detail,health}){l->setTextFormat(Qt::PlainText);l->setWordWrap(true);l->setTextInteractionFlags(Qt::TextSelectableByMouse);}
        health->setStyleSheet("background:#123449;color:#a4eddd;padding:10px;border-radius:6px");
        filter->setPlaceholderText("查找任务、进程或节点");
        filter->setClearButtonEnabled(true);
        connect(filter,&QLineEdit::textChanged,this,[this]{redraw();inspect();});
        connect(tasks,&QTableWidget::currentCellChanged,this,[this]{inspect();});
        tasks->setSelectionBehavior(QAbstractItemView::SelectRows);
        tasks->setAlternatingRowColors(true);
        info->setWordWrap(true);
        layout->addWidget(header);layout->addWidget(health);layout->addWidget(runs);layout->addWidget(info);
        tasks->setHorizontalHeaderLabels({"任务","类型","模式 / 并行度","状态","进程","周期 ms","P95 ms","累计","每秒"});
        tasks->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        tasks->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
        tasks->setToolTip("阶段按工作项计数，P95 为每步阶段总耗时");
        tasks->setEditTriggers(QAbstractItemView::NoEditTriggers);tasks->verticalHeader()->hide();
        auto* taskLine=new QHBoxLayout(taskBar);
        taskLine->setContentsMargins(0,0,0,0);
        taskLine->addWidget(new QLabel("装备任务"));taskLine->addWidget(equipment);
        for(auto [label,action]:{std::pair{"按需","auto"},{"持续运行","start"},{"停用","stop"},{"重启","restart"}}){
            auto* button=new QPushButton(label);taskLine->addWidget(button);
            connect(button,&QPushButton::clicked,this,[this,action]{act("equipment_task",action);});
        }
        taskLine->addStretch();
        taskDetail->setTextFormat(Qt::PlainText);taskDetail->setWordWrap(true);
        connect(equipment,&QComboBox::currentIndexChanged,this,[this]{describeTask();});
        taskBar->hide();taskDetail->hide();
        layout->addWidget(taskBar);layout->addWidget(taskDetail);
        layout->addWidget(filter);layout->addWidget(tasks);layout->addWidget(detail);
        auto* line=new QHBoxLayout(buttons);line->setContentsMargins(0,0,0,0);
        for(auto [name,op]:{std::pair{"运行","play"},{"暂停","pause"},{"单步","step"},{"检查点","checkpoint"},
                {"停止实例","stop"},{"从检查点恢复","recover"},{"打开显控","display"}}){
            auto* b=new QPushButton(name);b->setObjectName(op);line->addWidget(b);actions<<b;
            connect(b,&QPushButton::clicked,this,[this,op]{act(op);});
        }
        layout->addWidget(buttons);layout->addWidget(notice);
        connect(runs,&QComboBox::currentIndexChanged,this,[this]{tasks->setCurrentCell(-1,-1);redraw();inspect();});
        buttons->setEnabled(false);
        if(origin.scheme()!="http"||(origin.host()!="localhost"&&origin.host()!="127.0.0.1")||!origin.userInfo().isEmpty()){
            notice->setText("请使用本机服务或本机隧道地址");return;
        }
        if(reportOnce) QTimer::singleShot(12000,this,[]{QCoreApplication::exit(2);});
        auto* timer=new QTimer(this);connect(timer,&QTimer::timeout,this,[this]{poll();});timer->start(750);poll();
    }
};
int main(int argc,char** argv){
    QApplication app(argc,argv);
    Manager manager;manager.show();return app.exec();
}
