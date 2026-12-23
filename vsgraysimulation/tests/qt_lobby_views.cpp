// Offscreen interaction test. Synthetic rows exercise reordering and selection;
// Kaikoura integration separately exercises the authenticated service feed.
#include "Workspace.h"
#include <QTemporaryDir>
#include <QtTest/QTest>
#include <stdexcept>

using namespace vsgraysim::gui;
static void check(bool condition,const char* problem) {
    if(!condition)throw std::runtime_error(problem);
}
// Opt-in real service path, only used with the isolated accounts in kaikoura_publications.py.
static void testPublications(){
    Workspace w;
    w.show();
    auto* tabs=w.findChild<QTabWidget*>();
    auto* table=w.findChild<QTableWidget*>("worldList");
    auto button=[&](QString title){
        for(auto* b:w.findChildren<QPushButton*>())if(b->text()==title)return b;
        throw std::runtime_error("missing publication action");
    };
    tabs->setCurrentIndex(1);
    QComboBox* versions=nullptr;
    check(QTest::qWaitFor([&]{
        for(auto* combo:w.findChildren<QComboBox*>())
            if(combo->itemText(1).startsWith("发布版"))versions=combo;
        return versions&&table->rowCount()==3;
    },8000),"catalogue and user version");
    check(!button("上线到大厅")->isEnabled(),"draft must not be shared");
    versions->setCurrentIndex(1);
    auto submit=[&](QString action,QString name){
        auto* b=button(action);
        check(b->isEnabled()&&b->isVisible(),"publication action not available");
        QTimer::singleShot(40,[name]{
            if(auto* d=qobject_cast<QInputDialog*>(QApplication::activeModalWidget())){
                d->setTextValue(name);d->accept();
            }else if(auto* d=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                d->button(QMessageBox::Yes)->click();
        });
        QTest::mouseClick(b,Qt::LeftButton);
    };
    submit("上线到大厅","Qt 共享");
    tabs->setCurrentIndex(0);
    auto select=[&](QString name){
        return QTest::qWaitFor([&]{
            for(int row=0;row<table->rowCount();++row){
                const auto data=table->item(row,0)->data(Qt::UserRole).toJsonObject();
                if(data["name"]==name){table->selectRow(row);return true;}
            }
            return false;
        },7000);
    };
    check(select("Qt 共享"),"Qt list");
    submit("改名","Qt 改名");
    check(select("Qt 改名"),"Qt rename");
    submit("下线",{});
    check(QTest::qWaitFor([&]{return table->rowCount()==3;},7000),"Qt offline");
    qInfo("Qt shared publication, rename and delist passed");
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    QTemporaryDir config;
    check(config.isValid(),"temporary settings");
    QCoreApplication::setOrganizationName("vsgraysim-tests");
    QCoreApplication::setApplicationName("lobby-views");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,config.path());
    if(app.arguments().contains("--test-publications")){
        testPublications();
        return 0;
    }
    qputenv("VSGRAYSIM_SERVICE_URL","invalid:/"); // no login or shared state
    {
        Workspace w;
        w.show();
        WorldLobby* lobby=nullptr;
        for(auto* widget:w.findChildren<QWidget*>())
            if(auto* child=dynamic_cast<WorldLobby*>(widget))lobby=child;
        auto* table=w.findChild<QTableWidget*>("worldList");
        auto* list=w.findChild<QToolButton*>("viewList");
        auto* cards=w.findChild<QToolButton*>("viewCards");
        check(lobby&&table&&list&&cards,"lobby controls");
        auto* grid=table->parentWidget()->findChild<QListView*>("lobbyGrid");
        check(grid&&grid->model()==table->model()&&grid->selectionModel()==table->selectionModel(),"one selection model");
        lobby->reset({{"account","one"},{"node","local"},{"client_id","offline"}});
        const auto frame=[&](bool reverse,int tick){
            QJsonArray worlds;
            for(int i=0;i<2;++i){
                const int n=reverse?1-i:i;
                const auto name=n?"rain":"clear";
                worlds.append(QJsonObject{{"scenario_id",name},{"name",name},{"state","paused"},
                    {"run_id",n?"r2":"r1"},{"seconds",double(tick)},{"role","owner"},
                    {"roster",QJsonObject{{"people",QJsonArray{}}}}});
            }
            lobby->frame({{"account","one"},{"scheduler",QJsonObject{{"node","local"}}},{"scenarios",worlds}});
            QTest::qWait(50);
        };
        frame(false,1);
        check(cards->isChecked()&&grid->isVisible()&&!table->isVisible(),"default card mode");
        const auto second=grid->visualRect(grid->model()->index(1,0));
        check(second.top()==grid->visualRect(grid->model()->index(0,0)).top()&&
              grid->viewport()->rect().contains(second),"two shared worlds must fit side by side");
        const auto selected=[&]{return table->item(table->currentRow(),0)->text();};
        QTest::mouseClick(grid->viewport(),Qt::LeftButton,{},grid->visualRect(grid->model()->index(1,0)).center());
        check(selected()=="rain","click second card");
        QTest::mouseClick(list,Qt::LeftButton);
        check(table->isVisible()&&selected()=="rain"&&table->selectionModel()->isRowSelected(1),"card to list");
        frame(true,9);
        check(selected()=="rain"&&table->currentRow()==0&&table->item(0,4)->text()=="9.00 s","selection survived live reorder");
        QTest::mouseClick(table->viewport(),Qt::LeftButton,{},table->visualItemRect(table->item(1,3)).center());
        QTest::mouseClick(cards,Qt::LeftButton);
        check(selected()=="clear"&&grid->currentIndex().row()==1&&grid->currentIndex().column()==0,"list to cards");
        QTest::keyClick(grid,Qt::Key_Left);
        check(selected()=="rain","keyboard navigation");
        auto* tasks=w.findChild<QTableWidget*>("taskList");
        tasks->setRowCount(7);
        for(int i=0;i<7;++i)tasks->setItem(i,0,new QTableWidgetItem(QString::number(i)));
        auto* taskGrid=tasks->parentWidget()->findChild<QListView*>("lobbyGrid");
        QTest::qWait(50);
        check(taskGrid->viewport()->rect().contains(taskGrid->visualRect(tasks->model()->index(6,0))),
            "default task layout must show all seven rows");
        auto* tabs=w.findChild<QTabWidget*>();
        tabs->setCurrentIndex(1);
        auto* instances=w.findChild<QTableWidget*>("instanceList");
        instances->setRowCount(2);
        for(int row=0;row<2;++row)instances->setItem(row,0,new QTableWidgetItem(QString::number(row)));
        auto* instanceGrid=instances->parentWidget()->findChild<QListView*>("lobbyGrid");
        QTest::qWait(60);
        QTest::mouseClick(instanceGrid->viewport(),Qt::LeftButton,{},instanceGrid->visualRect(instances->model()->index(1,0)).center());
        check(instances->currentRow()==1&&selected()=="rain","independent tab selections");
        QTest::mouseClick(instanceGrid->viewport(),Qt::LeftButton,{},instanceGrid->viewport()->rect().bottomRight()-QPoint(5,5));
        check(instances->currentRow()==1&&instanceGrid->selectionModel()->isSelected(instances->model()->index(1,0)),
              "blank space must not clear selection");
        QTest::mouseClick(list,Qt::LeftButton);
        check(instances->isVisible()&&instances->currentRow()==1,"instance table switch");
    }
    // The same view must reflow when placed in a narrower host.
    {
        auto* table=new QTableWidget(2,6);
        LobbyViews panel(table,LobbySection::Worlds);
        panel.resize(480,350);
        panel.showCards(true);
        panel.show();
        QTest::qWait(50);
        auto* grid=panel.findChild<QListView*>("lobbyGrid");
        check(grid->visualRect(grid->model()->index(1,0)).top()>=grid->gridSize().height(),"single-column layout");
    }
    Workspace restored;
    check(restored.findChild<QToolButton*>("viewList")->isChecked(),"preference persisted");
    return 0;
}
