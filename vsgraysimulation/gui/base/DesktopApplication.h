#pragma once

#include <QStringList>

namespace vsgraysim::ui {
// Handoff to another independent application. Managed render and simulation
// jobs must retain a process::Child instead.
bool openDesktopApplication(const QString& program, const QStringList& arguments);
}
