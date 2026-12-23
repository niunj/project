// Run by kaikoura_director.py against an isolated, authenticated world.
#include <QCheckBox>
#include <QTimeEdit>
#include "SimulationDirectorWindow.h"
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QDialog>
#include <QTreeWidget>
#include <QPushButton>
#include <QTest>
#include <QUrl>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QTextStream>
#include <iostream>

int main(int argc,char** argv){
    QApplication app(argc,argv);
    vsgraysim::gui::SimulationDirectorWindow window(QUrl(qEnvironmentVariable("VSGRAYSIM_SERVICE_URL")),qEnvironmentVariable("DIRECTOR_RUN"),"air");
    window.show();
    auto* earth=window.findChild<QWidget*>("directorEarth");
    auto* clock=window.findChild<QLabel*>("directorClock");
    auto* weather=window.findChild<QLabel*>("directorWeather");
    auto* status=window.findChild<QLabel*>("serviceCommandNotice");
    const auto out=qEnvironmentVariable("DIRECTOR_OUT");
    auto wait=[&](auto ok,const char* label,int timeout=30000){
        if(QTest::qWaitFor(ok,timeout))return;
        std::cerr<<"frame "<<earth->property("frameTick").toString().toStdString()<<" revision "<<earth->property("frameRevision").toString().toStdString()<<" world revision "<<clock->property("worldRevision").toString().toStdString()<<" "<<label<<" "<<clock->text().toStdString()<<" "<<weather->text().toStdString()<<" "<<status->text().toStdString()<<"\n";
        window.grab().save(out+"/failed.png");std::exit(2);
    };
    auto click=[&](const char* name){
        auto* control=window.findChild<QPushButton*>(name);
        wait([&]{return control&&control->isVisible()&&control->isEnabled();},name);
        QTest::mouseClick(control,Qt::LeftButton);
    };
    auto aligned=[&]{
        return !earth->property("frameTick").toByteArray().isEmpty() &&
            earth->property("frameTick").toString()==clock->property("worldTick").toString() &&
            earth->property("frameRevision").toString()==clock->property("worldRevision").toString();
    };
    wait([&]{return aligned()&&weather->text().contains("15.0")&&
              window.findChild<QLabel*>("directorResources")->text().contains("air");},"Qt first frame",65000);
    const auto tick=clock->property("worldTick").toLongLong();
    window.grab().save(out+"/qt-rain.png");
    auto* preset=window.findChild<QComboBox*>("weatherPreset");
    preset->setCurrentIndex(preset->findData("snow"));
    window.findChild<QDoubleSpinBox*>("airTemperature")->setValue(-6.5);
    window.findChild<QCheckBox*>("setDirectorUtc")->setChecked(true);
    window.findChild<QTimeEdit*>("directorUtc")->setTime(QTime(0,34,56));
    click("applyWeather");
    wait([&]{return aligned()&&weather->text().contains("-6.5")&&weather->text().contains("中雪")&&weather->text().contains("00:34:56");},"same-tick snow");
    if(clock->property("worldTick").toLongLong()!=tick)return 3;
    window.grab().save(out+"/qt-snow.png");
    auto oldCamera=earth->property("cameraRevision").toLongLong();
    QTest::keyClick(earth,Qt::Key_Right);
    wait([&]{return earth->property("cameraRevision").toLongLong()>oldCamera;},"paused camera");
    const auto moved=earth->property("cameraRevision").toLongLong();
    click("directorGlobe");
    wait([&]{return earth->property("cameraRevision").toLongLong()>moved;},"globe");
    const auto globe=earth->property("cameraRevision").toLongLong();
    click("directorLocal");
    wait([&]{return earth->property("cameraRevision").toLongLong()>globe&&aligned();},"local");
    click("step");
    wait([&]{return aligned()&&clock->property("worldTick").toLongLong()==tick+1;},"Qt step");
    click("play");
    wait([&]{return clock->property("worldTick").toLongLong()>tick+3;},"Qt play");
    if(qEnvironmentVariableIsSet("DIRECTOR_PROFILE")){
        QFile stream(out+"/qt-ticks.csv");
        if(!stream.open(QIODevice::WriteOnly|QIODevice::Truncate))return 5;
        QTextStream records(&stream);
        auto last=earth->property("frameTick").toLongLong();
        QElapsedTimer interval;
        interval.start();
        records<<QDateTime::currentMSecsSinceEpoch()<<",start\n";
        while(interval.elapsed()<10000){
            QTest::qWait(10);
            const auto sample=earth->property("frameTick");
            if(sample.isValid()&&sample.toLongLong()!=last){
                last=sample.toLongLong();
                records<<QDateTime::currentMSecsSinceEpoch()<<','<<last<<'\n';
            }
        }
        records<<QDateTime::currentMSecsSinceEpoch()<<",end\n";
    }
    click("directorResourceOpen");
    auto* resources=window.findChild<QTreeWidget*>("directorResourceRows");
    auto* dialog=window.findChild<QDialog*>("directorResourceDialog");
    wait([&]{
        int devices=0;
        for(int i=0;i<resources->topLevelItemCount();++i){
            auto* row=resources->topLevelItem(i);
            if(row->text(0).endsWith("-radar")&&row->text(3)!="—"&&row->text(4).contains("份/s")&&row->text(4).section(' ',0,0).toDouble()>0)++devices;
        }
        return devices==2;
    },"receiver performance");
    dialog->grab().save(out+"/qt-resources.png");
    dialog->close();
    click("pause");
    wait([&]{return aligned()&&clock->property("phase").toString()=="paused"&&window.findChild<QPushButton*>("step")->isEnabled();},"Qt pause");
    std::cout<<"Qt director PASS "<<clock->text().toStdString()<<std::endl;
    window.close();
    wait([&]{return !window.isVisible();},"release session",1500);
    return 0;
}
