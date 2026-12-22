#pragma once
#include <QNetworkRequest>
#include <QUrl>

namespace vsgraysim::gui {
// Send the credential only when opening a session at the configured local endpoint.
inline void authorizeServiceSession(QNetworkRequest& request) {
    const QUrl origin(qEnvironmentVariable("VSGRAYSIM_SERVICE_URL","http://127.0.0.1:8765"));
    const auto url=request.url();
    if (url.path()!="/api/v1/sessions" || url.scheme()!="http" || origin.scheme()!=url.scheme() ||
        url.port()!=origin.port() || !url.userInfo().isEmpty()) return;
    const auto local=[](const QString& h){return h=="localhost" || h=="127.0.0.1";};
    if (!local(url.host()) || !local(origin.host())) return;
    const auto token=qgetenv("VSGRAYSIM_ACCESS_TOKEN");
    if (!token.isEmpty()) request.setRawHeader("Authorization","Bearer "+token);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
}
}
