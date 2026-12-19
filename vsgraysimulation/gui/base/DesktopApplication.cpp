#include "DesktopApplication.h"
#include <vsgraysim/process/Process.h>
#include <QDebug>

namespace vsgraysim::ui {
bool openDesktopApplication(const QString& program, const QStringList& arguments) {
    std::vector<std::string> args;
    args.reserve(arguments.size());
    for (const auto& argument : arguments) args.push_back(argument.toStdString());
    try {
        process::openApplication(program.toStdString(), args);
        return true;
    } catch (const std::exception& error) {
        qWarning() << "Desktop handoff failed" << program << error.what();
        return false;
    }
}
}
