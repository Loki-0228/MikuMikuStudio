#pragma once

#include "core/motion_edit.hpp"
#include "mikumikustudio/core_camera.hpp"
#include <vulkan/vulkan.h>
#include <QElapsedTimer>
#include <QWidget>
#include <functional>
#include <memory>

class QVulkanInstance;
class QComboBox;
class QSpinBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSplitter;
class QTimer;

namespace mikumikustudio::desktop {
class Timeline;
class Viewport;

class Editor final : public QWidget {
public:
    Editor(QVulkanInstance& instance, bool allowSoftware);
    ~Editor() override;
    bool OpenModel(const QString& file);
    bool OpenMotion(const QString& file);
    bool SaveBones(const QString& file);
    bool Dirty() const;
    std::uint64_t DrawCount() const;
    std::uint64_t EvaluationCount() const { return evaluations_; }
    QString Error() const { return error_; }

private:
    void closeEvent(QCloseEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;
    void UpdateCompactLayout();
    void Load(const QString& path);
    bool CanDiscard();
    void SetPlaying(bool play);
    void Seek(int frame);
    void RefreshKey(bool trackChanged = true);
    void RefreshCommands();
    void ChangeKey(int action);
    bool Sample(const core::Model&, const core::Motion&, int, std::shared_ptr<const core::Pose>&);
    void ShowFrame();
    void Fail(const QString& message);
    void Translate();
    QString Text(const char* zh, const char* ja, const char* en) const;

    std::shared_ptr<const core::Model> model_;
    std::shared_ptr<const core::Pose> pose_;
    core::MotionEdit edit_;
    core::CameraPose camera_;
    QString modelPath_, motionPath_, error_;
    Viewport* viewport_;
    Timeline* timeline_;
    QSplitter* splitter_;
    QComboBox *bone_, *language_;
    QWidget* properties_;
    QSpinBox* frame_;
    QDoubleSpinBox* values_[6];
    double original_[6]{};
    QPushButton *open_, *motion_, *save_, *register_, *undo_, *redo_, *play_, *preview_;
    QLabel *status_, *position_, *rotation_;
    QTimer* timer_;
    QElapsedTimer elapsed_;
    int current_ = 0, start_ = 0, last_ = 300;
    std::uint64_t evaluations_ = 0;
    bool draft_ = false;
};
} // namespace mikumikustudio::desktop
