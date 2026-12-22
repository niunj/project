#include "../../gui/ServiceSession.h"
#include "ServiceConnection.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include "base/DesktopApplication.h"
#include <QRegularExpression>

namespace vsgraysim::gui::display {
namespace {
class LocalService {
public:
    explicit LocalService(const QUrl& origin) : origin_(origin) { network_.setProxy(QNetworkProxy::NoProxy); }
    ~LocalService() {
        if (id_.isEmpty()) return;
        QString ignored;
        request("DELETE", "/sessions/" + QString::fromUtf8(id_), ignored);
    }
    bool open(QString& error) {
        if (origin_.scheme() != "http" || (origin_.host() != "127.0.0.1" && origin_.host() != "localhost") ||
            !origin_.userInfo().isEmpty() || origin_.hasQuery() || origin_.hasFragment() ||
            (!origin_.path().isEmpty() && origin_.path() != "/")) {
            error = QObject::tr("请输入本机仿真服务地址，例如 http://127.0.0.1:8765。");
            return false;
        }
        id_ = request("POST", "/sessions", error, R"({"client_kind":"qt"})").value("client_id").toString().toUtf8();
        return !id_.isEmpty();
    }
    QJsonObject request(const QByteArray& method, const QString& path, QString& error, const QByteArray& body = {}) {
        auto url = origin_;
        url.setPath("/api/v1" + path);
        QNetworkRequest request(url);
        ::vsgraysim::gui::authorizeServiceSession(request);
        request.setTransferTimeout(2300);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        if (!id_.isEmpty()) request.setRawHeader("X-Client-Id", id_);
        if (!body.isEmpty()) request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        auto* reply = network_.sendCustomRequest(request, method, body);
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        if (!reply->isFinished()) loop.exec(QEventLoop::ExcludeUserInputEvents);
        const auto result = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() != QNetworkReply::NoError)
            error = result.value("message").toString(reply->errorString());
        reply->deleteLater();
        return result;
    }
private:
    QUrl origin_;
    QNetworkAccessManager network_;
    QByteArray id_;
};
}

QUrl localServiceUrl() {
    return QUrl(qEnvironmentVariable("VSGRAYSIM_SERVICE_URL", "http://127.0.0.1:8765"));
}

ServiceConnection resolveServiceConnection(const QUrl& origin, const QString& run, QString& error) {
    if (!QRegularExpression("^r[1-9][0-9]*$").match(run).hasMatch()) {
        error = QObject::tr("请输入运行会话 ID，例如 r1。");
        return {};
    }
    LocalService service(origin);
    if (!service.open(error)) return {};
    const auto status = service.request("GET", "/runs/" + run + "/native-preview", error);
    if (!error.isEmpty()) return {};
    const auto path = status.value("ipc_directory").toString();
    const auto session = status.value("scene_session_id").toString();
    const auto state = status.value("state").toString();
    const QFileInfo directory(path);
    if (!status.value("initialized").toBool() || state == "stopped" || state == "fault" ||
        session.isEmpty() || !directory.isAbsolute() || !directory.isDir()) {
        error = QObject::tr("会话 %1 尚未就绪。请在仿真主控中检查运行状态。").arg(run);
        return {};
    }
    return {directory.canonicalFilePath(), session, status.value("generation_id").toString()};
}

void openServiceDisplay(const QUrl& origin, QWidget* parent) {
    QString error;
    QJsonArray runs;
    {
        LocalService service(origin);
        if (service.open(error)) runs = service.request("GET", "/runs", error).value("runs").toArray();
    }
    QStringList choices, ids;
    for (const auto& item : runs) {
        const auto run = item.toObject();
        const auto state = run.value("state").toString();
        if (!run.value("initialized").toBool() || state == "stopped" || state == "fault") continue;
        const auto id = run.value("run_id").toString();
        choices << id + " · " + run.value("project_id").toString();
        ids << id;
    }
    if (choices.isEmpty()) {
        QMessageBox::information(parent, QObject::tr("连接共享仿真会话"),
            error.isEmpty() ? QObject::tr("当前没有可连接的运行会话。请先在仿真主控启动工程。") : error);
        return;
    }
    bool accepted = false;
    const auto choice = QInputDialog::getItem(parent, QObject::tr("连接共享仿真会话"),
        QObject::tr("运行会话"), choices, 0, false, &accepted);
    const int index = choices.indexOf(choice);
    if (!accepted || index < 0) return;
    if (!::vsgraysim::ui::openDesktopApplication(QCoreApplication::applicationFilePath(),
        {"--service-run=" + ids[index], "--service-url=" + origin.toString()}))
        QMessageBox::warning(parent, QObject::tr("显控启动失败"), QObject::tr("无法打开所选会话的 Qt 显控。"));
}
}
