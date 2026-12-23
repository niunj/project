#pragma once

#include <QByteArray>
#include <vsgraysim/scheduling/ResourceScheduler.h>
#include <vsgraysim/process/ProcessPool.h>
#include <QString>

#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>

namespace vsgraysim::service {
class ModelLibrary;
struct WorkspaceError { int status; const char* code; const char* message; };

class WebWorkspace {
public:
    using Json = nlohmann::json;
    struct Frame {
        QByteArray payload;
        Json stamp;
    };

    WebWorkspace(QString projectRoot, QString scratch, const ModelLibrary&, scheduling::ResourceScheduler&, QString account = {});
    // Only the same service event loop may share owners for a live world.
    void shareRunRenderers(WebWorkspace& root){runRenderers_=root.runRenderers_;}
    Json workerStatus() const;
    void appendRunProcesses(const QString& statusPath,Json& rows,std::set<int>& owners) const;
    ~WebWorkspace();

    bool available() const;
    void setFrameNotification(std::function<void()> notify);
    Json layout(const QString& topic, const std::string& project, const std::string& revision) const;
    Json save(const QString& topic, const std::string& project, const std::string& revision, const Json&, const std::string& author);
    Json history(const QString& topic, const std::string& project, const std::string& revision,
                 std::optional<uint64_t> before = std::nullopt) const;
    Json historicalLayout(const QString& topic, const std::string& project, const std::string& revision,
                          uint64_t draftRevision) const;
    Json restoreLayout(const QString& topic, const std::string& project, const std::string& revision,
                       const Json&, const std::string& author);
    Json publishSnapshot(const QString& topic, const std::string& project, const std::string& revision,
                         const Json&, const std::string& author);
    Json publications(const QString& topic, const std::string& project, const std::string& revision) const;
    Json publishedLayout(const QString& topic, const std::string& project, const std::string& revision,
                         const std::string& snapshotId) const;
    Json publicationPayload(const std::string& project, const std::string& revision, const std::string& id) const;
    Json checkedPayload(const QString& topic, const std::string& project, const std::string& revision,
                        const std::string& id, const Json& payload) const;
    Json previewDeployment(Json layout, const Json& plan) const;
    Json deployment(const Json& layout) const;
    Json bindModel(const QString& topic, const std::string& project, const std::string& revision, const Json&, const std::string& author);
    Json open(const std::string& owner, const QString& topic, const QString& statusPath,
              const Json& camera, const Json& positions, const Json& model = nullptr,
              const Json& bindings = Json::object(), const Json& deployment = nullptr, const Json& sharedLayout = nullptr,
              bool measurement = false, bool video = false, bool rtcOnly = false);
    Json rtc(const std::string& owner,const std::string& id,const Json& offer=nullptr,
             std::function<QByteArray(Frame)> pack={});
    void camera(const std::string& owner, const std::string& id, const Json&);
    Frame frame(const std::string& owner, const std::string& id, const QByteArray& after);
    void close(const std::string& owner);
    void close(const std::string& owner,const std::string& id);
    void sweep();

private:
    struct View;
    struct RunRenderers;
    std::shared_ptr<RunRenderers> runRenderers_;
    View& view(const std::string& owner, const std::string& id);
    void write(View&);
    void restart(View&);
    void updateFrameIntervals();
    QString layoutPath(const std::string& project, const std::string& revision) const;
    Json composeLayout(const QString& topic, const std::string& project, const std::string& revision,
                       const Json& stored) const;
    Json readHistory(const std::string& project, const std::string& revision, const Json& head,
                     uint64_t draftRevision) const;
    void saveLayout(const std::string& project, const std::string& revision, Json&);
    void publishLayout(const QString& topic, const Json&);
    QString root_, scratch_, renderer_, drafts_;
    const ModelLibrary& models_;
    scheduling::ResourceScheduler& scheduler_;
    process::ProcessPool pool_;
    std::function<void()> notify_;
    std::map<std::string, std::unique_ptr<View>> views_;
};
}
