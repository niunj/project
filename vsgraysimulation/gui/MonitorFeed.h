#pragma once
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>
#include <functional>

namespace vsgraysim::gui {
// One bounded server-sent event response per session. No credentials in URLs.
// Reopen normal stream boundaries immediately. Invalid sessions must log in again.
class MonitorFeed final : public QObject {
    QPointer<QNetworkReply> active_;
    QByteArray buffer_;
    QString session_;
    QUrl origin_;
    QNetworkAccessManager& net_;
    QTimer retry_;
    bool received_=false,brief_=false;

    void open(){
        if(active_||session_.isEmpty())return;
        QNetworkRequest req(origin_.resolved(QUrl(brief_?"/api/v1/monitor/stream?view=workspace":"/api/v1/monitor/stream")));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        req.setRawHeader("X-Client-Id",session_.toUtf8());
        req.setTransferTimeout(5500);
        buffer_.clear();received_=false;
        auto* reply=net_.get(req);
        active_=reply;
        connect(reply,&QNetworkReply::readyRead,this,[this,reply]{
            buffer_+=reply->readAll();
            while(true){
                const auto end=buffer_.indexOf("\n\n");
                if(end<0)break;
                const auto record=buffer_.left(end);
                buffer_.remove(0,end+2);
                const auto i=record.indexOf("data: ");
                if(i<0)continue;
                const auto obj=QJsonDocument::fromJson(record.mid(i+6)).object();
                if(!obj["runs"].isArray()||!obj["scheduler"].isObject())continue;
                received_=true;
                frame(obj);
            }
        });
        connect(reply,&QNetworkReply::finished,this,[this,reply]{
            reply->deleteLater();active_=nullptr;
            const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if(status==401){session_.clear();offline(true);return;}
            if(!received_||reply->error()!=QNetworkReply::NoError){
                offline(false);retry_.start(1000);
            }else retry_.start(0);
        });
    }
public:
    std::function<void(const QJsonObject&)> frame;
    std::function<void(bool)> offline;
    explicit MonitorFeed(QNetworkAccessManager& net):net_(net){
        retry_.setSingleShot(true);
        connect(&retry_,&QTimer::timeout,this,[this]{open();});
    }
    void start(const QUrl& origin,const QString& session,bool brief=false){
        brief_=brief;
        if(session_==session)return;
        if(active_){active_->disconnect(this);active_->abort();active_->deleteLater();active_=nullptr;}
        session_=session;origin_=origin;open();
    }
};
}
