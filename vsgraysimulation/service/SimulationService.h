#pragma once

#include "AccountDirectory.h"
#include <QHttpServer>
#include <QLockFile>
#include <vsgraysim/scheduling/ResourceScheduler.h>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTimer>

#include <nlohmann/json.hpp>
#include <chrono>
#include <deque>
#include <set>
#include <tuple>
#include <map>
#include <memory>

namespace vsgraysim::service {
class WebWorkspace;
class ModelLibrary;
class SimulationService final : public QObject {
public:
    SimulationService(QString root, QString web, QString catalogFile = {});
    ~SimulationService() override;
    quint16 listen(quint16 port);

private:
    using Json = nlohmann::json;
    using Clock = std::chrono::steady_clock;
    struct Run;
    struct MonitorStream;
    struct FrameWait;
    void pruneControls(const Run&);
    bool online(const std::string&) const;
    QHttpServerResponse coordinate(Run&, const std::string&, const Json&);
    Json roster(const Run&, const std::string&) const;
    Run* activeWorld(const std::string&) const;
    Json lobbyRows(const std::string&) const;
    Json monitorSnapshot(const std::string& account, bool brief=false) const;
    void pushMonitors();
    std::map<std::string,std::unique_ptr<MonitorStream>> monitors_;
    Clock::time_point nextMonitor_{};
    uint64_t monitorSequence_=0;
    struct SurfaceWait;
    struct Lease {
        std::string owner, run, generation, kind;
        uint32_t target = 0;
        Clock::time_point expiry;
    };
    struct Submission {
        std::string path;
        QByteArray body;
        Json response;
    };
    struct Session {
        Clock::time_point expiry;
        std::map<std::string, Submission> submissions;
        std::string author, account, sharedView;
        // Set once at session creation. Seat ownership is still checked live.
        std::string instrumentRun, instrumentGeneration;
        uint32_t instrumentId=0, instrumentPlatform=0;
    };

    QHttpServerResponse handle(const QHttpServerRequest&);
    QHttpServerResponse dispatch(const QHttpServerRequest&);
    QHttpServerResponse runRequest(const QHttpServerRequest&, Run&, const QStringList&);
    void launch(Run&, const QString& checkpoint = {});
    void admitStarts();
    void persist(Run&);
    bool restoreRuns(const QString& catalog,const std::string& node);
    QString stateRoot_;
    std::unique_ptr<QLockFile> stateLock_;
    Json schedulerStatus(const std::string& account) const;
    struct AccountSpace {
        std::unique_ptr<ModelLibrary> models;
        std::unique_ptr<WebWorkspace> workspace;
    };
    WebWorkspace& workspaceFor(const std::string& account);
    struct Editors {
        uint64_t revision=0;
        std::set<std::string> members;
    };
    using DraftKey=std::tuple<std::string,std::string,std::string>;
    std::map<DraftKey,Editors> editors_;
    AccountDirectory accounts_;
    void poll();
    void refresh(Run&);
    void flushFrameWaiters();
    void flushSurfaceWaiters();
    QHttpServerResponse surface(const Run&, const QByteArray& after) const;
    void publishDemand(Run&);
    void dispatchNext(Run&);
    Json queue(Run&, const std::string& operation, Json command, const std::string& lease);
    std::string newJob(const Run&, const std::string& kind);
    Json createLease(Run&, const std::string& owner, const Json&);
    const Lease& requireLease(const Run&, const std::string& owner,
                              const std::string& id, const std::string& kind, uint32_t target) const;
    Json resourceSummary(const Run&) const;
    Json resourceDetails(const Run&) const;
    Json clusterStatus() const;
    Json directorStatus(Run&,const std::string& account) const;
    Json runStatus(const Run&, bool native = false) const;

    QString root_, web_, catalogFile_;
    QTemporaryDir cache_{QStringLiteral("/tmp/vsgsvc-XXXXXX")};
    std::unique_ptr<ModelLibrary> models_;
    size_t maxWorldWorkers_, maxConcurrentLoads_, maxRunRecords_, accountSlots_=1;
    scheduling::ResourceScheduler scheduler_;
    std::unique_ptr<WebWorkspace> workspace_;
    std::map<std::string,AccountSpace> spaces_;
    QHttpServer http_;
    struct StreamServer final : QTcpServer {
        QTcpSocket* nextPendingConnection() override;
    } socket_;
    QTimer timer_;
    Json catalog_;
    std::map<std::string,Json> lobby_;
    std::map<std::string, std::unique_ptr<Run>> runs_;
    std::deque<std::string> startupQueue_;
    std::map<std::string, Json> jobs_;
    std::map<std::string, Session> sessions_;
    std::map<std::pair<std::string,std::string>, std::unique_ptr<FrameWait>> frameWaiters_;
    std::map<std::string, std::unique_ptr<SurfaceWait>> surfaceWaiters_;
    std::map<std::string, Lease> leases_;
    uint64_t nextRun_ = 0;
};
}
