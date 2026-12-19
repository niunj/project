#pragma once
#include <QWidget>
#include <functional>
#include <future>
#include <optional>
#include <vsgraysim/engine/World.h>
class QComboBox;
class QLabel;
namespace vsgraysim::ui {
// Uses the existing designer's authoritative world and publication transaction.
class SceneAuthoringPanel final : public QWidget {
  public:
    SceneAuthoringPanel(std::function<engine::IWorldEditor *()> world, std::function<void()> changed,
                        QWidget *parent = nullptr);

  private:
    std::function<engine::IWorldEditor *()> world_;
    std::function<void()> changed_;
    QComboBox *objects_;
    QLabel *status_;
    std::optional<earth::VoxelScene::ImportPreparation> import_;
    earth::VoxelSceneSnapshotPtr importBase_;
    earth::VoxelSceneSnapshotPtr voxelUndoBase_,voxelUndoResult_;
    void refresh();
    void sculpt();
    void editVolume(bool paint);
    void undoVolume();
    void material();
    void impactCrush();
    void environment();
    void import(bool terrain);
    void run(std::function<void()>);
    engine::IWorldEditor &world();
    std::string selected();
};
} // namespace vsgraysim::ui
