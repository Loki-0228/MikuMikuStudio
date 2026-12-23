#include "editor.hpp"
#include "timeline.hpp"
#include "viewport.hpp"
#include "core/motion_export.hpp"
#include "mikumikustudio/frame_limits.hpp"

#include <QComboBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QQuaternion>
#include <QResizeEvent>
#include <QSaveFile>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTimer>
#include <QVulkanInstance>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mikumikustudio::desktop {
namespace {
void ApplyEditorStyles(QWidget& editor) {
    editor.setStyleSheet(R"(
        QWidget#properties { background: palette(alternate-base); border-radius: 5px; }
        QWidget#properties QLabel:enabled { color: palette(light); }
        QPushButton, QComboBox, QAbstractSpinBox {
            border: 1px solid #467475; border-radius: 4px; padding: 4px 6px; min-height: 20px;
            selection-background-color: palette(highlight); selection-color: palette(highlighted-text);
        }
        QComboBox, QAbstractSpinBox { background: palette(base); color: palette(text); }
        QPushButton { background: palette(button); color: palette(button-text); }
        QPushButton:hover:enabled, QComboBox:hover:enabled, QAbstractSpinBox:hover:enabled {
            background: #285356; border-color: palette(light);
        }
        QPushButton:pressed:enabled { background: #163739; }
        QPushButton:focus, QComboBox:focus, QAbstractSpinBox:focus { border-color: palette(highlight); }
        QPushButton#registerKey:enabled, QPushButton#play:enabled, QPushButton:checked:enabled {
            background: palette(highlight); color: palette(highlighted-text); border-color: palette(highlight);
        }
        QPushButton#registerKey:hover:enabled, QPushButton#play:hover:enabled, QPushButton:checked:hover {
            background: #63dcd1;
        }
        QPushButton#registerKey:pressed:enabled, QPushButton#play:pressed:enabled, QPushButton:checked:pressed {
            background: #2aada5;
        }
        QPushButton#registerKey:focus, QPushButton#play:focus, QPushButton:checked:focus {
            border-color: #ecfffc;
        }
        QPushButton:disabled, QComboBox:disabled, QAbstractSpinBox:disabled {
            color: #95aeac; background: #1b3034; border-color: palette(mid);
        }
        QComboBox QAbstractItemView {
            color: palette(text); background: palette(base); border: 1px solid #467475;
            selection-background-color: palette(highlight); selection-color: palette(highlighted-text);
        }
    )");
}

core::Bytes Read(const QString& path) {
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
        throw std::runtime_error("Cannot open input");
    const auto size = file.size();
    if (size < 1 || size > 512 * 1024 * 1024)
        throw std::runtime_error("Expected a non-empty file up to 512 MiB");
    core::Bytes bytes(static_cast<std::size_t>(size));
    if (file.read(reinterpret_cast<char*>(bytes.data()), size) != size)
        throw std::runtime_error("Incomplete input");
    return bytes;
}

void SelectDevice(Viewport& view, bool software) {
    const auto adapters = view.availablePhysicalDevices();
    int selected = -1;
    for (int i = 0; i < adapters.size(); ++i) {
        const auto type = adapters[i].deviceType;
        if (type == VK_PHYSICAL_DEVICE_TYPE_CPU && !software) continue;
        if (selected < 0 || adapters[selected].deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ||
            type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) selected = i;
    }
    if (selected < 0) throw std::runtime_error("No Vulkan device. Software rendering requires --allow-software.");
    view.setPhysicalDeviceIndex(selected);
}
}

Editor::Editor(QVulkanInstance& instance, bool allowSoftware) {
    setWindowTitle("MikuMikuStudio");
    setAcceptDrops(true);
    auto view = std::make_unique<Viewport>();
    view->setVulkanInstance(&instance);
    SelectDevice(*view, allowSoftware);
    viewport_ = view.get();

    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(8, 8, 8, 6);
    column->setSpacing(6);
    auto* toolbar = new QHBoxLayout;
    column->addLayout(toolbar);
    auto button = [&](const char* id, QBoxLayout* row) {
        auto* b = new QPushButton(this);
        b->setObjectName(id);
        b->setMinimumHeight(32);
        row->addWidget(b);
        return b;
    };
    open_ = button("open", toolbar);
    motion_ = button("motion", toolbar);
    save_ = button("save", toolbar);
    toolbar->addStretch();
    undo_ = button("undo", toolbar);
    redo_ = button("redo", toolbar);
    language_ = new QComboBox(this);
    language_->setObjectName("language");
    language_->addItems({"简体中文", "日本語", "English"});
    toolbar->addWidget(language_);
    splitter_ = new QSplitter(Qt::Horizontal, this);
    splitter_->setObjectName("workspaceSplitter");
    splitter_->setChildrenCollapsible(false);
    splitter_->setHandleWidth(6);
    column->addWidget(splitter_, 1);
    auto* container = QWidget::createWindowContainer(view.release(), splitter_);
    container->setMinimumSize(140, 112);
    container->setFocusPolicy(Qt::StrongFocus);
    splitter_->addWidget(container);

    properties_ = new QWidget(splitter_);
    properties_->setObjectName("properties");
    auto* controls = new QVBoxLayout(properties_);
    controls->setContentsMargins(10, 8, 10, 8);
    controls->setSpacing(6);
    splitter_->addWidget(properties_);
    splitter_->setStretchFactor(0, 1);
    splitter_->setStretchFactor(1, 0);
    bone_ = new QComboBox(properties_);
    bone_->setObjectName("bone");
    bone_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    bone_->setMinimumContentsLength(10);
    controls->addWidget(bone_);
    auto* grid = new QGridLayout;
    controls->addLayout(grid);
    position_ = new QLabel(properties_);
    rotation_ = new QLabel(properties_);
    grid->addWidget(position_, 0, 1);
    grid->addWidget(rotation_, 0, 2);
    for (int axis = 0; axis < 3; ++axis) {
        const auto label = QString(QChar('X' + axis));
        grid->addWidget(new QLabel(label, properties_), axis + 1, 0);
        for (int col = 0; col < 2; ++col) {
            auto* value = values_[axis + 3 * col] = new QDoubleSpinBox(properties_);
            value->setObjectName((col ? "r" : "") + label.toLower());
            value->setRange(col ? -360. : -99999., col ? 360. : 99999.);
            value->setDecimals(col ? 2 : 3);
            value->setSingleStep(col ? 1. : .1);
            value->setKeyboardTracking(false);
            value->setMinimumWidth(84);
            value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            grid->addWidget(value, axis + 1, col + 1);
            connect(value, &QDoubleSpinBox::valueChanged, this, [this] {
                draft_ = false;
                for (int i = 0; i < 6; ++i) draft_ |= values_[i]->value() != original_[i];
                error_.clear();
                RefreshCommands();
            });
        }
    }
    auto* registration = new QHBoxLayout;
    controls->addLayout(registration);
    register_ = button("registerKey", registration);
    controls->addStretch();
    properties_->setMinimumSize(238, 140);
    properties_->setMaximumWidth(310);
    auto* playback = new QHBoxLayout;
    column->addLayout(playback);
    play_ = button("play", playback);
    frame_ = new QSpinBox(this);
    frame_->setObjectName("frame");
    frame_->setRange(0, frame_limits::maximum);
    frame_->setKeyboardTracking(false);
    playback->addWidget(frame_);
    status_ = new QLabel(this);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    playback->addWidget(status_, 1);
    preview_ = button("preview", playback);
    preview_->setCheckable(true);
    timeline_ = new Timeline(this);
    timeline_->setObjectName("timeline");
    column->addWidget(timeline_);

    ApplyEditorStyles(*this);
    resize(1024, 600);
    UpdateCompactLayout();
    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    timer_->setInterval(8);
    connect(timer_, &QTimer::timeout, this, [this] {
        const auto next = start_ + elapsed_.elapsed() * 30 / 1000;
        if (next != current_) Seek(static_cast<int>(std::min<qint64>(next, last_)));
        if (next >= last_) SetPlaying(false);
    });
    connect(play_, &QPushButton::clicked, this, [this] { SetPlaying(!timer_->isActive()); });
    connect(preview_, &QPushButton::toggled, this, [this](bool clean) {
        properties_->setVisible(!clean);
        timeline_->setVisible(!clean);
        Translate();
    });
    connect(open_, &QPushButton::clicked, this, [this] {
        Load(QFileDialog::getOpenFileName(this, open_->text(), {}, "PMX (*.pmx *.PMX)"));
    });
    connect(motion_, &QPushButton::clicked, this, [this] {
        Load(QFileDialog::getOpenFileName(this, motion_->text(), {}, "VMD (*.vmd *.VMD)"));
    });
    connect(save_, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getSaveFileName(this, save_->text(), "bones.vmd", "VMD (*.vmd)");
        if (!path.isEmpty()) SaveBones(path);
    });
    connect(register_, &QPushButton::clicked, this, [this] { ChangeKey(0); });
    connect(undo_, &QPushButton::clicked, this, [this] { ChangeKey(-1); });
    connect(redo_, &QPushButton::clicked, this, [this] { ChangeKey(1); });
    connect(language_, &QComboBox::currentIndexChanged, this, [this] { Translate(); });
    connect(bone_, &QComboBox::currentIndexChanged, this, [this] { RefreshKey(); });
    connect(frame_, &QSpinBox::valueChanged, this, [this](int f) { SetPlaying(false); Seek(f); });
    timeline_->onSeek = [this](int f) { SetPlaying(false); Seek(f); };
    viewport_->onError = [this](const QString& message) { Fail(message); };
    viewport_->onOrbit = [this](float x, float y, float zoom) {
        camera_.yaw += x * .01f;
        camera_.pitch = std::clamp(camera_.pitch + y * .01f, -1.56f, 1.56f);
        camera_.distance = std::clamp(camera_.distance * std::pow(.9f, zoom), -5000.f, -1.f);
        ShowFrame();
    };
    auto shortcut = [this](QKeySequence key, QPushButton* trigger) {
        connect(new QShortcut(key, this), &QShortcut::activated, trigger, &QPushButton::click);
    };
    shortcut(QKeySequence::Open, open_);
    shortcut(QKeySequence::Save, save_);
    shortcut(QKeySequence::Undo, undo_);
    shortcut(QKeySequence::Redo, redo_);
    shortcut(Qt::Key_Space, play_);
    shortcut(Qt::Key_F11, preview_);
    connect(new QShortcut(Qt::Key_Escape, this), &QShortcut::activated, this, [this] {
        if (preview_->isChecked()) preview_->setChecked(false);
        else if (draft_) RefreshKey();
    });
    Translate();
    RefreshKey();
}

Editor::~Editor() {
    timer_->stop();
    viewport_->onError = {};
    viewport_->onOrbit = {};
    // Release the swap chain while the parent and its Wayland surface still exist.
    viewport_->ReleaseSurface();
}

void Editor::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    UpdateCompactLayout();
}

void Editor::UpdateCompactLayout() {
    if (!splitter_ || !properties_) return;
    const Qt::Orientation target = width() >= height() ? Qt::Horizontal : Qt::Vertical;
    if (splitter_->orientation() != target) {
        splitter_->setOrientation(target);
    }
    if (target == Qt::Horizontal) {
        properties_->setMaximumWidth(310);
        properties_->setMaximumHeight(QWIDGETSIZE_MAX);
    } else {
        properties_->setMaximumWidth(QWIDGETSIZE_MAX);
        properties_->setMaximumHeight(280);
    }
}

QString Editor::Text(const char* zh, const char* ja, const char* en) const {
    return QString::fromUtf8(language_->currentIndex() == 0 ? zh : language_->currentIndex() == 1 ? ja : en);
}

void Editor::Translate() {
    open_->setText(Text("打开模型", "モデルを開く", "Open model"));
    motion_->setText(Text("载入动作", "モーション", "Load motion"));
    save_->setText(Text("另存骨骼动作", "ボーンを保存", "Save bones as"));
    save_->setToolTip(Text("仅导出骨骼关键帧，不含表情和 IK", "ボーンのみ。表情と IK は含みません",
                            "Exports only bone keys. Morphs and IK switches are excluded."));
    register_->setText(Text("◇ 登记关键帧", "◇ キー登録", "◇ Register key"));
    undo_->setText(Text("撤销", "元に戻す", "Undo"));
    redo_->setText(Text("重做", "やり直す", "Redo"));
    position_->setText(Text("位置", "位置", "Position"));
    rotation_->setText(Text("旋转 °", "回転 °", "Rotation °"));
    bone_->setAccessibleName(Text("骨骼", "ボーン", "Bone"));
    frame_->setAccessibleName(Text("当前帧", "現在フレーム", "Current frame"));
    language_->setAccessibleName(Text("界面语言", "表示言語", "Language"));
    preview_->setText(preview_->isChecked() ? Text("返回编辑", "編集に戻る", "Edit") :
                                             Text("预览", "プレビュー", "Preview"));
    timeline_->setAccessibleName(Text("骨骼时间轴", "ボーンタイムライン", "Bone timeline"));
    timeline_->setToolTip(Text("左右逐帧，上下跳到关键帧", "左右でフレーム移動、上下でキー移動",
                              "Left and right step frames. Up and down move between keys."));
    for (int i = 0; i < 6; ++i)
        values_[i]->setAccessibleName((i < 3 ? position_ : rotation_)->text() + " " + QChar('X' + i % 3));
    RefreshCommands();
}

void Editor::RefreshCommands() {
    const bool playing = timer_->isActive();
    play_->setText(playing ? Text("暂停", "一時停止", "Pause") : Text("播放", "再生", "Play"));
    play_->setEnabled(model_ && !draft_);
    frame_->setEnabled(model_ && !draft_);
    motion_->setEnabled(bool(model_));
    save_->setEnabled(!draft_ && !edit_.Data().bones.empty());
    undo_->setEnabled(!playing && !draft_ && edit_.CanUndo());
    redo_->setEnabled(!playing && !draft_ && edit_.CanRedo());
    properties_->setEnabled(!playing && bone_->currentIndex() >= 0);
    bone_->setEnabled(!draft_);
    timeline_->setEnabled(model_ && !draft_);
    if (!error_.isEmpty()) status_->setText(error_);
    else if (draft_) status_->setText(Text("待登记 · Esc 取消", "未登録 · Esc で取消", "Pending key · Esc cancels"));
    else if (model_) status_->setText((Dirty() ? "* " : "") + QFileInfo(modelPath_).fileName());
    else status_->setText(Text("拖入 PMX 模型", "PMX をドロップ", "Drop a PMX model"));
    status_->setToolTip(status_->text());
}

void Editor::Fail(const QString& message) {
    error_ = message;
    timer_->stop();
    RefreshCommands();
}

bool Editor::Sample(const core::Model& model, const core::Motion& motion, int frame,
                    std::shared_ptr<const core::Pose>& result) {
    auto pose = std::make_shared<core::Pose>();
    std::string error;
    if (!core::Evaluate(model, motion, frame, *pose, error, viewport_->Skinner())) {
        Fail(QString::fromStdString(error));
        return false;
    }
    ++evaluations_;
    result = std::move(pose);
    error_.clear();
    return true;
}

bool Editor::OpenModel(const QString& path) try {
    auto model = std::make_shared<core::Model>();
    std::string error;
    if (!core::DecodePmx(Read(path), *model, error)) {
        Fail(QString::fromStdString(error));
        return false;
    }
    if (!Sample(*model, {}, 0, pose_)) return false;
    timer_->stop();
    model_ = std::move(model);
    modelPath_ = path;
    motionPath_.clear();
    edit_ = core::MotionEdit{};
    current_ = 0;
    last_ = 300;
    camera_ = {};
    const QSignalBlocker quiet(bone_);
    bone_->clear();
    for (const auto& bone : model_->bones) bone_->addItem(QString::fromStdU32String(bone.name));
    RefreshKey();
    ShowFrame();
    return true;
} catch (const std::exception& e) {
    Fail(QString::fromUtf8(e.what()));
    return false;
}

bool Editor::OpenMotion(const QString& path) try {
    if (!model_) {
        Fail(Text("请先打开模型", "先にモデルを開いてください", "Open a model first"));
        return false;
    }
    core::Motion motion;
    std::string error;
    if (!core::DecodeVmd(Read(path), motion, error)) {
        Fail(QString::fromStdString(error));
        return false;
    }
    core::MotionEdit candidate(std::move(motion));
    if (!Sample(*model_, candidate.Data(), 0, pose_)) return false;
    timer_->stop();
    edit_ = std::move(candidate);
    current_ = 0;
    last_ = 300;
    auto extend = [&](const auto& tracks) {
        for (const auto& t : tracks)
            if (!t.keys.empty()) last_ = std::max(last_, static_cast<int>(t.keys.back().frame));
    };
    extend(edit_.Data().bones);
    extend(edit_.Data().morphs);
    extend(edit_.Data().ik);
    motionPath_ = path;
    RefreshKey();
    ShowFrame();
    return true;
} catch (const std::exception& e) {
    Fail(QString::fromUtf8(e.what()));
    return false;
}

bool Editor::SaveBones(const QString& path) {
    if (!model_ || draft_ || path.isEmpty()) return false;
    const QFileInfo output(path);
    if (output.isSymLink() || output == QFileInfo(modelPath_) ||
        (!motionPath_.isEmpty() && output == QFileInfo(motionPath_))) {
        Fail(Text("请选择另一个输出文件", "別の出力先を選択してください", "Choose a different output file"));
        return false;
    }
    core::Bytes bytes;
    std::string error;
    if (!core::EncodeBoneVmd(model_->name, edit_.Data(), bytes, error)) {
        Fail(QString::fromStdString(error));
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()) != qint64(bytes.size()) ||
        !file.commit()) {
        Fail(file.errorString());
        return false;
    }
    error_.clear();
    edit_.MarkSaved();
    RefreshCommands();
    return true;
}

void Editor::RefreshKey(bool trackChanged) {
    draft_ = false;
    const QSignalBlocker quiet(frame_);
    frame_->setValue(current_);
    timeline_->SetFrame(current_);
    std::vector<uint32_t> keys;
    if (model_ && bone_->currentIndex() >= 0) {
        const auto& name = model_->bones[bone_->currentIndex()].name;
        const auto key = edit_.Sample(name, current_);
        const auto& q = key.rotation;
        const auto angles = QQuaternion(q[3], q[0], q[1], q[2]).toEulerAngles();
        for (int i = 0; i < 6; ++i) {
            const QSignalBlocker block(values_[i]);
            values_[i]->setValue(i < 3 ? key.translation[i] : angles[i - 3]);
            original_[i] = values_[i]->value();
        }
        if (trackChanged) for (const auto& track : edit_.Data().bones)
            if (track.name == name) {
                for (const auto& k : track.keys) keys.push_back(k.frame);
                break;
            }
    }
    if (trackChanged) timeline_->SetTrack(keys);
    RefreshCommands();
}

void Editor::ChangeKey(int action) try {
    if (!model_ || bone_->currentIndex() < 0 || timer_->isActive()) return;
    // Keep the published motion and undo branch intact until the new pose evaluates.
    auto next = edit_;
    bool changed;
    if (action == 0) {
        const auto& name = model_->bones[bone_->currentIndex()].name;
        auto key = next.Sample(name, current_);
        for (int i = 0; i < 3; ++i)
            if (values_[i]->value() != original_[i]) key.translation[i] = float(values_[i]->value());
        if (values_[3]->value() != original_[3] || values_[4]->value() != original_[4] || values_[5]->value() != original_[5]) {
            const auto q = QQuaternion::fromEulerAngles(values_[3]->value(), values_[4]->value(), values_[5]->value());
            key.rotation = {q.x(), q.y(), q.z(), q.scalar()};
        }
        changed = next.Set(name, key);
    } else changed = action < 0 ? next.Undo() : next.Redo();
    if (changed) {
        if (!Sample(*model_, next.Data(), current_, pose_)) return;
        edit_ = std::move(next);
        last_ = std::max(last_, current_);
        ShowFrame();
    }
    RefreshKey();
} catch (const std::exception& e) { Fail(QString::fromUtf8(e.what())); }

bool Editor::Dirty() const { return draft_ || edit_.Dirty(); }
std::uint64_t Editor::DrawCount() const { return viewport_->DrawCount(); }
void Editor::ShowFrame() { viewport_->SetScene(model_, pose_, camera_); }

void Editor::SetPlaying(bool play) {
    if (play && model_ && !draft_) {
        error_.clear();
        if (current_ >= last_) Seek(0);
        if (!error_.isEmpty()) return;
        start_ = current_;
        elapsed_.restart();
        timer_->start();
    } else timer_->stop();
    RefreshCommands();
}

void Editor::Seek(int frame) {
    if (!model_ || draft_ || frame == current_) return;
    if (!Sample(*model_, edit_.Data(), frame, pose_)) {
        const QSignalBlocker quiet(frame_);
        frame_->setValue(current_);
        return;
    }
    current_ = frame;
    RefreshKey(false);
    ShowFrame();
}

bool Editor::CanDiscard() {
    SetPlaying(false);
    return !Dirty() || QMessageBox::question(this, windowTitle(),
        Text("放弃未保存的骨骼修改？", "未保存のボーン編集を破棄しますか？", "Discard unsaved bone edits?"),
        QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
}

void Editor::Load(const QString& path) {
    if (path.isEmpty() || !CanDiscard()) return;
    if (path.endsWith(".vmd", Qt::CaseInsensitive)) OpenMotion(path);
    else OpenModel(path);
}

void Editor::closeEvent(QCloseEvent* e) {
    if (!CanDiscard()) return e->ignore();
    viewport_->ReleaseSurface();
    e->accept();
}
void Editor::dragEnterEvent(QDragEnterEvent* e) {
    const auto paths = e->mimeData()->urls();
    if (paths.size() == 1 && paths.front().isLocalFile()) {
        const auto suffix = QFileInfo(paths.front().toLocalFile()).suffix().toLower();
        if (suffix == "pmx" || suffix == "vmd") e->acceptProposedAction();
    }
}
void Editor::dropEvent(QDropEvent* e) {
    const auto paths = e->mimeData()->urls();
    if (paths.size() == 1 && paths.front().isLocalFile()) {
        Load(paths.front().toLocalFile());
        e->acceptProposedAction();
    }
}
} // namespace mikumikustudio::desktop
