#include "earth_archive_roam.h"
#include <QGuiApplication>
#include <QDebug>
#include <stdexcept>

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    auto args = app.arguments().mid(1);
    if (args.value(0) == "--native-roam") args.removeFirst();
    unsigned frames = 0;
    if (args.size() == 3 && args[1] == "--frames") {
        frames = args[2].toUInt();
        if (!frames) return 2;
        args = args.mid(0, 1);
    }
    if (args.size() != 1) {
        qCritical() << "Expected [--native-roam] <roam.json> [--frames N]";
        return 2;
    }
    try {
        return roamNativeEarthArchive(args.front(), frames);
    } catch (const std::exception& error) {
        qCritical() << "Earth roam" << error.what();
        return 1;
    }
}
