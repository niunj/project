#include "earth_archive_roam.h"
#include <QGuiApplication>
#include <QDebug>
#include <stdexcept>

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    auto args = app.arguments().mid(1);
    if (args.value(0) == "--native-roam") args.removeFirst();
    if(args.size()==3&&args[0]=="--gpu-producer"){
        try{return produceSharedEarth(args[2],args[1].toInt());}
        catch(const std::exception& e){qCritical()<<e.what();return 1;}
    }
    const bool shared=args.value(0)=="--shared-gpu";
    if(shared)args.removeFirst();
    unsigned frames = 0;
    if (args.size() == 3 && args[1] == "--frames") {
        frames = args[2].toUInt();
        if (!frames) return 2;
        args = args.mid(0, 1);
    }
    if (args.size() != 1) {
        qCritical() << "Expected [--native-roam] [--shared-gpu] <roam.json> [--frames N]";
        return 2;
    }
    try {
        if(shared)return roamSharedEarth(args.front(),frames);
        return roamNativeEarthArchive(args.front(), frames);
    } catch (const std::exception& error) {
        qCritical() << "Earth roam" << error.what();
        return 1;
    }
}
