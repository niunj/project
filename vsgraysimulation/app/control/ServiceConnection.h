#pragma once

#include <QString>
#include <QUrl>

class QWidget;

namespace vsgraysim::gui::display {
struct ServiceConnection {
    QString ipcDirectory;
    QString sceneSession;
    QString generation;
};

QUrl localServiceUrl();
ServiceConnection resolveServiceConnection(const QUrl&, const QString& run, QString& error);
void openServiceDisplay(const QUrl&, QWidget* parent);
}
