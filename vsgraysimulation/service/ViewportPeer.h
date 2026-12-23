#pragma once
#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>
#include <functional>
#include <nlohmann/json.hpp>

namespace vsgraysim::service {
// Runs on the workspace event loop. A slow peer cannot queue frames in Qt.
// Once a credit arrives, consume only the newest matching mailbox revision.
class ViewportPeer {
    using Json=nlohmann::json;
    QProcess process_;
    Json answer_;
    bool credit_=false;
    std::function<QByteArray()> pull_;
public:
    static QString executable(){return QCoreApplication::applicationDirPath()+"/vsgraysim_rtc";}
    static bool available(){
#ifdef VSGRAYSIM_RTC
        return QFileInfo(executable()).isExecutable();
#else
        return false;
#endif
    }
    ViewportPeer(const Json& offer,std::function<QByteArray()> pull,std::function<void(const Json&)> apply):pull_(std::move(pull)){
        process_.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        QObject::connect(&process_,&QProcess::readyReadStandardOutput,&process_,[this,apply=std::move(apply)]{
            Json camera;
            bool grant=false;
            while(process_.canReadLine()){
                auto msg=Json::parse(process_.readLine().toStdString(),nullptr,false);
                if(!msg.is_object()){process_.kill();return;}
                if(msg.value("credit",false))grant=true;
                else if(msg.value("type","")=="answer")answer_=std::move(msg);
                else if(msg.contains("camera")){
                    if(!msg.at("camera").is_object()){process_.kill();return;}
                    camera=std::move(msg.at("camera"));
                }
            }
            if(camera.is_object()){
                try{apply(camera);}catch(...){process_.kill();return;}
            }
            if(grant){credit_=true;notify();}
        });
        process_.start(executable(),QStringList{});
        process_.write(QByteArray::fromStdString(offer.dump()+"\n"));
    }
    ~ViewportPeer(){
        process_.blockSignals(true);
        if(process_.state()!=QProcess::NotRunning){process_.kill();process_.waitForFinished(150);}
    }
    Json status() const {
        if(process_.state()==QProcess::NotRunning)return {{"failed",true}};
        return answer_.is_null()?Json{{"pending",true}}:answer_;
    }
    void notify(){
        if(!credit_)return;
        try{
            auto data=pull_();
            if(data.isEmpty())return;
            credit_=false;
            if(process_.write(data)!=data.size())process_.kill();
        }catch(...){credit_=false;process_.kill();}
    }
};
}
