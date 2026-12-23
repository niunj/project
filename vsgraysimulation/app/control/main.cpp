#ifdef VSGRAYSIM_FORMAL_VALIDATION
#include "testing/FormalChainValidation.h"
#include "native_earth/ProductViewport.h"
#include <QPainter>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QPushButton>
#include <QMenu>
#include <QStatusBar>
#endif
/**
 * @file control/main.cpp
 * @brief 统一显控软件入口 — 启动即进入"链接装配"界面。
 *
 * 设计背景:
 *   不再为每类装备单独写一个显控程序, 而是进入统一显控工作台后, 直接展示
 *   仿真进程在线报告的平台/装备; 用户勾选装备完成链接装订后, 依装备与平台
 *   类型装配观测面板。提供综合、飞机、雷达、无人机模板，并支持自定义布局文件。
 *
 * 用法:
 *   vsgraysim_control                 # 进入链接装配界面
 *   vsgraysim_control --equipment=5,12  # (可选) 为各通道强制指定装备 id
 *   vsgraysim_control --workmode=aircraft       # 飞机操作台模板
 *   vsgraysim_control --workspace=/path/operator.workspace.json
 */

#include <QApplication>
#include <QSurfaceFormat>
#include <QTimer>
#include <QMessageBox>
#include <QMenuBar>
#include "ServiceConnection.h"
#include <QFileInfo>
#include <QSaveFile>
#include <QCryptographicHash>
#include <QPixmap>
#include <QFile>
#include <QSocketNotifier>
#include <fcntl.h>
#include <vsgraysim/broker/BrokerNet.h>

#include <spdlog/spdlog.h>
#include <spdlog/async.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>

#include "display/ControlWorkbench.h"
#include "display/VoxelEquipmentWorkbench.h"
#include "display/ConsoleSelector.h"
#include "base/ThemeManager.h"
#include <telemetry/TelemetryManager.h>

#ifndef QT6_PLUGIN_PATH
#  define QT6_PLUGIN_PATH ""
#endif

static void preferNvidiaVulkanIcd() {
    // Respect a deployment's explicit ICD, including software Vulkan for tests.
    for(const char* key:{"VK_DRIVER_FILES","VK_ICD_FILENAMES","VK_ICD_FILE_LIST"})
        if(const char* existing=std::getenv(key);existing&&*existing)return;
    const char* candidates[] = {
        "/usr/share/vulkan/icd.d/nvidia_icd.json",
        "/etc/vulkan/icd.d/nvidia_icd.json",
        nullptr
    };
    for (auto* p = candidates; *p; ++p) {
        if (access(*p, R_OK) == 0) {
            setenv("VK_ICD_FILE_LIST", *p, 0);
            break;
        }
    }
}

/// 解析 --key=value; 返回该 key 的值 (未找到返回空串)
static QString argValue(int argc, char** argv, const char* key)
{
    const QString prefix = QStringLiteral("--%1=").arg(QString::fromLatin1(key));
    for (int i = 1; i < argc; ++i) {
        QString a = QString::fromUtf8(argv[i]);
        if (a.startsWith(prefix)) return a.mid(prefix.size());
    }
    return {};
}
template<class F,class T> static nlohmann::json productDigest(const F& frame,const std::vector<T>& values){return {{"frame_id",frame.frame_id},{"sim_time",frame.sim_time},{"surface_revision",frame.surface_revision},{"payload_sha256",QCryptographicHash::hash(QByteArray::fromRawData(reinterpret_cast<const char*>(values.data()),qsizetype(values.size()*sizeof(T))),QCryptographicHash::Sha256).toHex().toStdString()}};}

static nlohmann::json radarDigest(const vsgraysim::RadarFrame& frame){
    auto out=productDigest(frame,frame.rd_map);
    if(frame.ground){
        out["ground_samples"]=frame.ground->size();
        out["ground_sha256"]=productDigest(frame,*frame.ground).at("payload_sha256");
    }
    return out;
}

int main(int argc, char** argv) {
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path exe = fs::read_symlink("/proc/self/exe", ec);
        if (!ec) {
            fs::path dir = exe.parent_path();
            for (int i = 0; i < 8 && !dir.empty(); ++i) {
                if (fs::exists(dir / "config", ec) && fs::exists(dir / "models", ec)) {
                    fs::current_path(dir);
                    break;
                }
                dir = dir.parent_path();
            }
        }
    }

    preferNvidiaVulkanIcd();

    if (QT6_PLUGIN_PATH[0] != 0)
        qputenv("QT_PLUGIN_PATH", QT6_PLUGIN_PATH);
    qputenv("QT_QPA_PLATFORM", "xcb");

    // 启动即进入工作台；--workmode 选择模板，--equipment 等待指定装备上线。
    QString workmode  = argValue(argc, argv, "workmode");
    const QString equip_str = argValue(argc, argv, "equipment");
    const QString workspace_file = argValue(argc, argv, "workspace");
    const auto equipmentView=argValue(argc,argv,"equipment-view");
    const auto consoleView=argValue(argc,argv,"console-view");
    const auto viewState=argValue(argc,argv,"view-state");
    const auto viewScene=argValue(argc,argv,"view-scene");
    const auto serviceRun=argValue(argc,argv,"service-run");
    const auto serviceEndpoint=argValue(argc,argv,"service-url");
    const bool managed=argValue(argc,argv,"view-managed")=="1";
    QString cockpit_profile=argValue(argc,argv,"cockpit-profile");
    QStringList forced_eq = equip_str.split(QLatin1Char(','), Qt::SkipEmptyParts);
    if(!equipmentView.isEmpty())forced_eq={equipmentView};

    QApplication app(argc, argv);
    app.setApplicationName("vsgraysim_control");
    app.setOrganizationName("vsgraysim");
    app.setApplicationDisplayName(QObject::tr("VSG Qt 显控"));
    using namespace vsgraysim::gui::display;
    const auto endpoint = serviceEndpoint.isEmpty() ? localServiceUrl() : QUrl(serviceEndpoint);
    ServiceConnection binding;
    if (!serviceRun.isEmpty()) {
        QString error;
        binding = resolveServiceConnection(endpoint, serviceRun, error);
        if (binding.ipcDirectory.isEmpty()) {
            QMessageBox::warning(nullptr, QObject::tr("共享会话连接失败"), error);
            return 69;
        }
        if(!viewScene.isEmpty()&&binding.sceneSession!=viewScene){
            qWarning()<<"Display scene changed before the instrument connected";
            return 69;
        }
        app.setProperty("displayServiceRun",serviceRun);
        app.setProperty("displayServiceUrl",endpoint.toString());
        qputenv("VSGRAYSIM_IPC_DIRECTORY", QFile::encodeName(binding.ipcDirectory));
    }
    vsgraysim::ui::ThemeManager::applyDarkTheme(&app);
    if(!cockpit_profile.isEmpty()&&!cockpit_profile.endsWith(".json"))cockpit_profile="config/cockpits/"+cockpit_profile+".json";
    auto voxel_equipment=argValue(argc,argv,"voxel-equipment");
    // Production always opens the existing online platform/equipment assembly.
    // Console skins are views of linked platforms, not a prerequisite to link.
    // The explicitly requested --voxel-equipment path remains a developer tool.

    {
        // 异步日志: 帧数据注入/渲染热路径不被日志 I/O 阻塞。
        spdlog::init_thread_pool(8192, 1);
        auto sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
        auto logger = std::make_shared<spdlog::async_logger>(
            "control", sink, spdlog::thread_pool(),
            spdlog::async_overflow_policy::block);
        logger->set_level(spdlog::level::info);
        logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] %v");
        spdlog::set_default_logger(logger);
    }

    spdlog::info("=== Display-Control Workbench (workmode={}) ===", workmode.toStdString());

    // 遥测初始化 (统一入口, 以工作模式或固定名作为服务名)
    auto telemetry = std::make_shared<vsgraysim::telemetry::TelemetryManager>();
    const std::string svc = workmode.isEmpty()
        ? std::string("control_assemble")
        : workmode.toStdString();
    telemetry->init(svc);

    // 初始化 CPU 基准
    vsgraysim::telemetry::TelemetryManager::readCpuPercent(true);

    // 定时健康上报 (CPU/内存)
    QTimer* health_timer = new QTimer();
    QObject::connect(health_timer, &QTimer::timeout, [telemetry]() {
        telemetry->setCpuPercent(
            vsgraysim::telemetry::TelemetryManager::readCpuPercent());
        telemetry->setMemBytes(
            vsgraysim::telemetry::TelemetryManager::readMemoryBytes());
    });
    health_timer->start(2000);

    int rc;
    {
        if(!voxel_equipment.isEmpty()){rc=vsgraysim::gui::display::runVoxelEquipmentWorkbench(voxel_equipment,argValue(argc,argv,"capture-equipment"),workmode.isEmpty()?"mission":workmode,cockpit_profile);}
        else {
        const bool platformMode=QStringList{"aircraft","helicopter","airliner","uav","aircraft_cockpit","uav_cockpit"}.contains(workmode);
        const bool separate=equipmentView.isEmpty()&&consoleView.isEmpty()&&!platformMode&&!qEnvironmentVariableIsSet("VSGRAYSIM_INLINE_DISPLAY_REFERENCE");
        vsgraysim::gui::display::ControlWorkbench window(workmode, forced_eq,nullptr,true,separate,!equipmentView.isEmpty());
        window.setExpectedScene((binding.sceneSession.isEmpty() ? viewScene : binding.sceneSession).toStdString());
        window.setPreferredPlatform(argValue(argc,argv,"preferred-platform").toUInt());
        if(!equipmentView.isEmpty()&&!binding.generation.isEmpty())
            window.connectEquipmentService(endpoint,serviceRun,binding.generation,equipmentView.toUInt());
        if(platformMode&&!binding.generation.isEmpty())
            window.connectPlatformService(endpoint,serviceRun,binding.generation);
        if (separate) {
            if (!serviceRun.isEmpty()) window.setWindowTitle(window.windowTitle() + " · " + serviceRun);
            window.menuBar()->addAction(QObject::tr("连接共享会话…"), &window,
                [&window, endpoint] { openServiceDisplay(endpoint, &window); });
        }
        if(!cockpit_profile.isEmpty()){QString error;if(!window.setCockpitProfile(cockpit_profile,error))QMessageBox::warning(&window,QObject::tr("无法打开机型显控台"),error);}
        if(!workspace_file.isEmpty()) {
            QString error;
            if(!window.importWorkspace(QFileInfo(workspace_file).absoluteFilePath(),error))
                QMessageBox::warning(&window,QObject::tr("无法载入工作台"),error);
        }
#ifdef VSGRAYSIM_FORMAL_VALIDATION
        if(qEnvironmentVariableIsSet("VSGRAYSIM_NATIVE_PRODUCT_PROBE"))
            window.setAttribute(Qt::WA_ShowWithoutActivating);
#endif
        window.show();
        if(!equipmentView.isEmpty())window.resize(900,650);
        QTimer stateTimer;stateTimer.setInterval(200);
#ifdef VSGRAYSIM_FORMAL_VALIDATION
        if(!equipmentView.isEmpty()&&!viewState.isEmpty()&&qEnvironmentVariableIsSet("VSGRAYSIM_WORKER_PROBE")
           &&argValue(argc,argv,"test-equipment-controls")=="1"){
            QObject::connect(&stateTimer,&QTimer::timeout,&window,[&]{
                const auto marker=viewState+".tune";
                if(QFile::exists(marker)){
                    auto* button=window.findChild<QPushButton*>("receiver_settings");
                    if(button&&button->isVisible()&&button->isEnabled()){
                        button->click();
                        auto* apply=window.findChild<QPushButton*>("settings_apply");
                        if(apply&&apply->isVisible()){
                            if(auto* box=window.findChild<QComboBox*>("field_waveform"))
                                box->setCurrentIndex(box->findData("phase_code"));
                            if(auto* box=window.findChild<QDoubleSpinBox*>("field_integration_ms"))
                                box->setValue(5.);
                            apply->click();
                            QFile::remove(marker);
                        }
                    }
                }
                for(const auto& mode:QStringList{"standby","single","continuous"}){
                    const auto file=viewState+"."+mode;
                    auto* button=window.findChild<QPushButton*>("mode_"+mode);
                    if(QFile::exists(file)&&button&&button->isVisible()&&button->isEnabled()){
                        button->click();
                        QFile::remove(file);
                    }
                }
            });
        }
        if(!consoleView.isEmpty() && !viewState.isEmpty() && qEnvironmentVariableIsSet("VSGRAYSIM_WORKER_PROBE")){
            if(argValue(argc,argv,"test-platform-controls")=="1") {
                QObject::connect(&stateTimer,&QTimer::timeout,&window,[&]{
                    QFile marker(viewState+".instrument");
                    if(!marker.open(QIODevice::ReadOnly))return;
                    const auto id=marker.readAll().trimmed().toUInt();
                    auto* button=window.findChild<QPushButton*>("platform_instruments");
                    if(!id||!button||!button->isVisible()||!button->menu())return;
                    auto* menu=button->menu();
                    menu->popup(button->mapToGlobal(QPoint(0,0)));
                    menu->hide();
                    for(auto* action:menu->actions())if(action->data().toUInt()==id){
                        action->trigger();
                        marker.remove();
                        return;
                    }
                });
                // Exercise the visible widgets in a test service, including the normal lease and acknowledgement.
                QObject::connect(&stateTimer,&QTimer::timeout,&window,[&,sent=false]()mutable{
                    if(!QFile::exists(viewState+".exercise"))return;
                    auto* submit=window.findChild<QPushButton*>("station_apply");
                    if(!submit||!submit->isVisible()||!submit->isEnabled())return;
                    if(!sent){
                        window.findChild<QDoubleSpinBox*>("station_heading")->setValue(92.);
                        window.findChild<QDoubleSpinBox*>("station_speed")->setValue(12.);
                        auto* climb=window.findChild<QDoubleSpinBox*>("station_climb");
                        if(climb&&climb->isVisible())climb->setValue(1.25);
                        sent=true;
                        submit->click();
                    }else if(window.statusBar()->currentMessage().contains("仿真已确认"))QFile::remove(viewState+".exercise");
                });
            }
            QObject::connect(&stateTimer,&QTimer::timeout,&window,[&]{
                if(!QFile::exists(viewState+".capture"))return;
                auto picture=window.grab();
                for(auto* view:window.findChildren<vsgraysim::viewport3d::Viewport3DView*>()){
                    if(!view->isVisible()||!view->isReady())continue;
                    const auto frame=view->grabFrame();
                    if(frame.isNull())return;
                    QPainter painter(&picture);
                    painter.drawImage(QRect(view->widget()->mapTo(&window,QPoint{}),view->widget()->size()),frame);
                    painter.end();
                    if(!picture.save(viewState+".png"))return;
                    QFile::remove(viewState+".capture");
                    break;
                }
            });
            stateTimer.start();
        }
#endif
        if(!equipmentView.isEmpty()&&!viewState.isEmpty()){
            QObject::connect(&stateTimer,&QTimer::timeout,&window,[&]{auto state=window.connectionStatus();const auto meta=vsgraysim::BrokerNet::instance().lastSimMeta();state["equipment_view"]=equipmentView.toUInt();state["expected_scene"]=viewScene.toStdString();state["pid"]=::getpid();state["scene_session_id"]=meta.scene_session_id;state["running"]=meta.running;state["online"]=vsgraysim::BrokerNet::instance().simOnline();state["client_id"]=vsgraysim::BrokerNet::instance().flightClientId();
                if(!meta.running){const auto id=equipmentView.toUInt();auto& broker=vsgraysim::SimDataBroker::instance();if(auto f=broker.visSnapshot(id))state["product"]=productDigest(*f,f->intensity);else if(auto f=broker.irSnapshot(id))state["product"]=productDigest(*f,f->radiance);else if(auto f=broker.radarSnapshot(id))state["product"]=radarDigest(*f);else if(auto f=broker.sarSnapshot(id))state["product"]=productDigest(*f,f->echo_data);else if(auto f=broker.sonarSnapshot(id))state["product"]={
                    {"frame_id",f->frame_id},{"sim_time",f->sim_time},{"tick",f->tick},{"surface_revision",f->surface_revision},
                    {"bottom",uint8_t(f->bottom)},{"water_depth_m",f->water_depth_m},{"clearance_m",f->clearance_m},{"two_way_ms",f->two_way_ms}};}
                const auto bytes=QByteArray::fromStdString(state.dump());if(bytes.size()<512*1024){QSaveFile file(viewState);if(file.open(QIODevice::WriteOnly)){file.write(bytes);file.commit();}}
#ifdef VSGRAYSIM_FORMAL_VALIDATION
                if(qEnvironmentVariableIsSet("VSGRAYSIM_WORKER_PROBE")&&QFile::exists(viewState+".capture")){window.grab().save(viewState+".png");if(auto radar=vsgraysim::SimDataBroker::instance().radarSnapshot(equipmentView.toUInt())){std::ofstream output((viewState+".rd-f32").toStdString(),std::ios::binary);output.write(reinterpret_cast<const char*>(radar->rd_map.data()),std::streamsize(radar->rd_map.size()*sizeof(std::complex<float>)));}QFile::remove(viewState+".capture");}
#endif
            });stateTimer.start();
        }
        std::unique_ptr<QSocketNotifier> commands;QByteArray commandBuffer;
        if(managed){::fcntl(STDIN_FILENO,F_SETFL,::fcntl(STDIN_FILENO,F_GETFL,0)|O_NONBLOCK);commands=std::make_unique<QSocketNotifier>(STDIN_FILENO,QSocketNotifier::Read,&window);QObject::connect(commands.get(),&QSocketNotifier::activated,&window,[&]{char bytes[1024];ssize_t count;while((count=::read(STDIN_FILENO,bytes,sizeof(bytes)))>0){commandBuffer.append(bytes,int(count));if(commandBuffer.size()>8192){app.quit();return;}}if(count==0){commands->setEnabled(false);app.quit();return;}int end;while((end=commandBuffer.indexOf('\n'))>=0){const auto command=commandBuffer.left(end);commandBuffer.remove(0,end+1);if(command=="quit")app.quit();else if(command=="raise"){window.showNormal();window.raise();window.activateWindow();}}});}
#ifdef VSGRAYSIM_FORMAL_VALIDATION
        if(equipmentView.isEmpty()&&consoleView.isEmpty())vsgraysim::gui::installFormalValidation(window);
#endif

        spdlog::info("Control Workbench entering event loop");
        rc = app.exec();
        if(qEnvironmentVariableIsSet("VSGRAYSIM_NATIVE_PRODUCT_PROBE"))spdlog::info("Display event loop ended");

        }
        if(qEnvironmentVariableIsSet("VSGRAYSIM_NATIVE_PRODUCT_PROBE"))spdlog::info("Display window released");
        vsgraysim::BrokerNet::instance().stop();
        if(qEnvironmentVariableIsSet("VSGRAYSIM_NATIVE_PRODUCT_PROBE"))spdlog::info("Display transport stopped");
        health_timer->stop();
        telemetry->shutdown();
        spdlog::info("Control Workbench exiting");
    }   // 窗口先析构 (析构链会打日志), 之后才能关异步日志线程池。
    spdlog::shutdown();
    return rc;
}
