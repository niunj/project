#pragma once

#include <QWidget>
#include <nlohmann/json_fwd.hpp>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QUrl;
class QPushButton;

namespace vsgraysim::gui {
class SimulationWorkerClient;

class SimulationServicePanel final : public QWidget {
public:
    SimulationServicePanel(SimulationWorkerClient&, const QUrl&, const QString& run, QWidget* parent = nullptr);
    void updateStatus(const nlohmann::json&);

private:
    SimulationWorkerClient& client_;
    QComboBox* platforms_;
    QComboBox* radioModes_;
    QLabel* radioLabel_;
    QLabel* cloudStatus_;
    QDoubleSpinBox *heading_, *speed_;
    QLabel *state_, *equipmentStatus_, *notice_;
    QPushButton *apply_, *openDisplay_;
};
}
