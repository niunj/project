#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QUrl>
#include <QPixmap>
#include <QPoint>
#include <nlohmann/json.hpp>
#include <array>
#include <functional>
#include <vector>

class QCloseEvent;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;

namespace vsgraysim::gui {
class ModelLibraryDialog final : public QDialog {
public:
    explicit ModelLibraryDialog(QWidget* parent = nullptr, const QUrl& endpoint = {}, const QString& model = {});
protected:
    void closeEvent(QCloseEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

private:
    using Json = nlohmann::json;
    using Reply = std::function<void(const Json&)>;
    struct Preview {
        QLabel* image = nullptr;
        QString id;
        QByteArray token;
        QPixmap pixels;
        QSize lastSize;
        Json specification;
        uint64_t generation = 0, sentCamera = 0, displayedCamera = 0;
        bool opening = false, fetching = false, sendingCamera = false;
    };
    void jsonRequest(const QByteArray& method, const QString& path, const Json& body, Reply);
    QNetworkReply* request(const QByteArray& method, const QString& path, const QByteArray& body = {},
                           const QByteArray& type = {}, const QByteArray& after = {});
    void loadModels(const QString& select = {});
    void showCatalog(const QString& prefer = {});
    void select(const Json&);
    void preview(bool measurement);
    void openPreview(Preview&);
    Json camera() const;
    void queueSensorPreview();
    void updateExperimentControls();
    void updateSensorControls();
    void editRegions();
    void editCell(const Json&);
    void sendCamera(Preview&);
    void readFrame(Preview&);
    void adjustCamera();
    void toggleSweep();
    void updateSweep();
    void stopSweep(bool completed = false);
    void save();
    void importModel();
    void showFrame(Preview&);
    void report(const QString&);

    QNetworkAccessManager network_;
    QUrl endpoint_;
    QByteArray session_;
    Preview visual_, measurement_;
    Json entries_ = Json::array(), selected_, regions_ = Json::array();
    uint64_t cameraRevision_ = 0;
    double yaw_ = 0., pitch_ = 0., zoom_ = 1.;
    double sweepStartYaw_ = 0.;
    QElapsedTimer sweepClock_;
    bool busy_ = false, poseDrag_ = false, pickingCell_ = false;
    Json pickRequest_;
    QPoint dragPosition_;
    QComboBox *models_, *library_, *representation_, *product_, *band_;
    QCheckBox* radarRays_;
    QComboBox* experiment_;
    QWidget *flowControls_, *lampControls_;
    QCheckBox *chamber_, *jet_;
    QDoubleSpinBox *windSpeed_, *windAzimuth_;
    struct LampControls {
        QCheckBox* enabled;
        QDoubleSpinBox *azimuth, *elevation, *irradiance;
    };
    std::array<LampControls,3> lamps_;
    QLabel *status_, *details_, *measurementStatus_, *sweepStatus_, *experimentHint_;
    QLineEdit* label_;
    std::array<QDoubleSpinBox*,3> angles_;
    std::vector<QLineEdit*> materials_;
    QPushButton *saveButton_, *importButton_, *regionsButton_, *sweepButton_, *pickButton_;
    QTimer *sensorRefresh_, *sweepTimer_;
};
}
