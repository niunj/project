#pragma once
#include <QMainWindow>
#include <nlohmann/json.hpp>
#include <chrono>
class QTimeEdit;
class QCheckBox;
class QUrl;
class QTreeWidget;
class QDialog;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

namespace vsgraysim::gui {
class SimulationWorkerClient;
class EarthScreen;
class SimulationServicePanel;

// Service-backed mode of the existing simulation control product. The only
// mutable 3D data owned here is the operator's private camera.
class SimulationDirectorWindow final : public QMainWindow {
public:
    SimulationDirectorWindow(const QUrl&,const QString& run,const QString& node);
private:
    using Json=nlohmann::json;
    void refresh(const Json&);
    void closeEvent(QCloseEvent*) override;
    bool disconnecting_=false;
    void refreshResources(const Json&);
    QPushButton* detailButton_;
    QDialog* detail_;
    QTreeWidget* table_;
    QLabel* detailTitle_;
    void pumpView();
    void closeView();
    SimulationWorkerClient* client_;
    EarthScreen* screen_;
    SimulationServicePanel* panel_;
    QLabel *clock_,*sample_,*resources_,*frame_;
    QWidget *editor_,*commands_;
    QComboBox* preset_;
    QTimeEdit *utc_;
    QCheckBox *setUtc_;
    QDoubleSpinBox *temp_,*duration_;
    QPushButton *apply_,*play_,*pause_,*step_,*save_,*stop_,*recover_;
    QString scope_,view_,revision_;
    QByteArray token_;
    uint64_t camera_=1,sent_=0;
    std::chrono::steady_clock::time_point retryAt_{};
    bool reading_=false,sending_=false;
};
}
