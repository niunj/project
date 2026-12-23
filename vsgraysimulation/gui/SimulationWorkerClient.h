#pragma once
#include <QObject>
#include <memory>
#include <QNetworkAccessManager>
#include <QUrl>
#include <map>
#include <QTemporaryDir>
#include <nlohmann/json.hpp>
#include <functional>
#include <optional>
#include <chrono>

namespace vsgraysim::gui {
// GUI supervisor only: no scene, solver or sensor GPU session lives here.
class SimulationWorkerClient final : public QObject {
public:
    explicit SimulationWorkerClient(QObject* parent=nullptr);
    ~SimulationWorkerClient() override;
    void start(const QString& project,bool recover=false);
    void connectDirector(const QUrl&,const QString& run,const QString& node);
    bool director() const {return director_;}
    void setWeather(const std::string& revision,const nlohmann::json& args);
    void connectService(const QUrl&, const QString& run);
    void connectEquipmentControls(const QUrl&,const QString& run,const QString& generation,uint32_t id);
    void sendStationSettings(bool equipment,uint32_t id,const nlohmann::json& args);
    void setAcquisition(uint32_t equipment,const QString& mode);
    void connectPlatformControls(const QUrl&, const QString& run, const QString& generation);
    bool commandPending() const {return serviceSubmitting_||!serviceJob_.isEmpty();}
    bool command(const std::string&);
    void postOperatorAction(const QString& action, nlohmann::json body);
    void setCourse(uint32_t platform, double heading, double speed,std::optional<double> climb={});
    void setRadioValidationMode(const QString&);
    std::function<void(const QString&)> serviceNotice;
    void poll();
    void restart();
    void shutdown();
    const nlohmann::json& status() const {return status_;}
    bool active() const {return !project_.isEmpty() || !serviceRun_.isEmpty();}
    std::function<void(const nlohmann::json&)> changed;
private:
    using Json = nlohmann::json;
    using Reply = std::function<void(Json, bool)>;
    void launch(bool recover);
    void pollService();
    void request(const QByteArray& method, const QString& path, Json body, Reply, const QString& lease = {});
    void acquire(const QString& kind, uint32_t target, std::function<void(QString)>);
    void releaseClock();
    void sendServiceCommand(const QString& path, const QString& kind, uint32_t target, Json body);
    QString runPath(const QString& tail = {}) const;
    QNetworkAccessManager network_;
    QUrl serviceUrl_;
    friend class SimulationDirectorWindow;
    bool director_=false;
    QString directorNode_;
    uint32_t equipmentStation_=0;
    QString pinnedGeneration_;
    QString serviceRun_, serviceClient_, serviceGeneration_, serviceJob_;
    std::map<std::pair<QString, uint32_t>, QString> serviceLeases_;
    std::chrono::steady_clock::time_point servicePolled_{}, serviceRenewed_{};
    bool serviceReading_ = false, serviceSubmitting_ = false;
    struct Local;
    std::unique_ptr<Local> local_;
    QTemporaryDir cache_;
    QString project_,directory_,generation_,recovery_;
    nlohmann::json status_=nlohmann::json::object();
    uint64_t seq_=0;

    bool closing_=false;
    std::chrono::steady_clock::time_point changedAt_,commandAt_;
    qint64 stamp_=-1;
};
}
