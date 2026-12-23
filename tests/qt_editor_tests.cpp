#include "qt/editor.hpp"
#include "qt/theme.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTimer>
#include <QVulkanInstance>
#include <QVulkanWindow>
#include <QtTest/QTest>

#include <iostream>
#include <stdexcept>

namespace {
using mikumikustudio::desktop::Editor;
namespace core = mikumikustudio::core;

void Check(bool ok, const QString& message) {
    if (!ok) throw std::runtime_error(message.toStdString());
}

template<class T>
T* Find(Editor& editor, const char* name) {
    auto* widget = editor.findChild<T*>(QString::fromLatin1(name));
    Check(widget, QString("Missing editor control %1").arg(name));
    return widget;
}

void Click(QPushButton* button) {
    Check(button->isVisible() && button->isEnabled(), "Unavailable button " + button->objectName());
    QTest::mouseClick(button, Qt::LeftButton);
}

void WaitForDraw(Editor& editor, std::uint64_t previous) {
    const bool drawn = QTest::qWaitFor([&] { return editor.DrawCount() > previous; }, 15000);
    Check(drawn, "Vulkan viewport did not draw. " + editor.Error());
}

void CheckLayout(Editor& editor, QSize expected) {
    QApplication::processEvents();
    Check(editor.size() == expected, QString("Expected %1x%2, got %3x%4")
        .arg(expected.width()).arg(expected.height()).arg(editor.width()).arg(editor.height()));
    for (const auto* name : {"bone", "frame", "x", "registerKey", "timeline", "play", "preview", "language"}) {
        const auto* control = Find<QWidget>(editor, name);
        Check(control->isVisible() && !control->size().isEmpty() &&
              editor.rect().contains(control->mapTo(&editor, control->rect().center())),
              QString("Control outside the editor: %1").arg(name));
    }
}

void CheckTheme(Editor& editor) {
    const QColor accent(0x39c5bb);
    const auto colors = editor.palette();
    Check(colors.highlight().color() == accent && colors.highlightedText().color().lightness() < 70,
          "Expected Miku green with dark selected text");
    Check(Find<QDoubleSpinBox>(editor, "x")->palette().highlight().color() == accent,
          "Number selection did not inherit the editor accent");
    for (auto name : {"play", "registerKey", "timeline"}) {
        const auto pixels = Find<QWidget>(editor, name)->grab().toImage();
        int count = 0;
        for (int y = 0; y < pixels.height(); ++y)
            for (int x = 0; x < pixels.width(); ++x)
                count += pixels.pixelColor(x, y) == accent;
        Check(count > 20, QString("Missing accent in %1").arg(name));
    }
}

void CheckSaved(const QString& file) {
    QFile saved(file);
    Check(saved.open(QIODevice::ReadOnly), "Cannot read saved VMD");
    const auto data = saved.readAll();
    std::string error;
    core::Motion motion;
    const bool decoded = core::DecodeVmd(core::Bytes(data.cbegin(), data.cend()), motion, error);
    Check(decoded, QString::fromStdString(error));
    Check(motion.bones.size() == 1 && motion.bones[0].name == U"\u3042" &&
          motion.bones[0].keys.size() == 2 && motion.morphs.empty() && motion.ik.empty(),
          "Saved motion should contain only the fixture bone track");
    const auto& keys = motion.bones[0].keys;
    Check(keys[0].frame == 0 && keys[0].translation[0] == 2 && keys[0].physics &&
          keys[1].frame == 3 && keys[1].translation == core::Vec3{7.25f, -2.5f, .75f} &&
          !keys[1].physics && keys[1].interpolation[4] == 0 && keys[1].interpolation[6] == 127,
          "Editing a key lost its translation, curve, physics switch or neighboring key");
}

void Exercise(Editor& editor, const QDir& dir) {
    const auto model = dir.filePath("sample.pmx");
    const auto motion = dir.filePath("sample.vmd");
    const auto output = dir.filePath("edited.vmd");
    if (!editor.OpenModel(model) || !editor.OpenMotion(motion))
        throw std::runtime_error(editor.Error().toStdString());
    editor.resize(800, 480);
    const auto initial = editor.DrawCount();
    editor.show();
    Check(QTest::qWaitForWindowExposed(&editor, 10000), "Editor window was not exposed");
    WaitForDraw(editor, initial);
    CheckLayout(editor, {800, 480});
    CheckTheme(editor);
    {
        auto* splitter = Find<QSplitter>(editor, "workspaceSplitter");
        const auto evalBefore = editor.EvaluationCount();
        Check(splitter->orientation() == Qt::Horizontal, "Landscape 800x480 must use horizontal splitter");
        editor.resize(480, 800);
        QApplication::processEvents();
        QTest::qWait(50);
        Check(splitter->orientation() == Qt::Vertical, "Portrait 480x800 must switch to vertical splitter");
        Check(editor.EvaluationCount() == evalBefore, "Compact orientation switch must not re-evaluate scene");
        editor.resize(800, 480);
        QApplication::processEvents();
        QTest::qWait(50);
        Check(splitter->orientation() == Qt::Horizontal, "Returning to 800x480 must restore horizontal splitter");
        Check(editor.EvaluationCount() == evalBefore, "Restoring landscape splitter must not re-evaluate scene");
    }

    auto* bone = Find<QComboBox>(editor, "bone");
    auto* language = Find<QComboBox>(editor, "language");
    auto* frame = Find<QSpinBox>(editor, "frame");
    auto* timeline = Find<QWidget>(editor, "timeline");
    auto* x = Find<QDoubleSpinBox>(editor, "x");
    auto* y = Find<QDoubleSpinBox>(editor, "y");
    auto* z = Find<QDoubleSpinBox>(editor, "z");
    auto* add = Find<QPushButton>(editor, "registerKey");
    auto* undo = Find<QPushButton>(editor, "undo");
    auto* redo = Find<QPushButton>(editor, "redo");
    auto* preview = Find<QPushButton>(editor, "preview");
    auto* play = Find<QPushButton>(editor, "play");
    Check(bone->count() == 2 && language->count() >= 3, "Missing bones or languages");
    bone->setCurrentIndex(0);
    frame->setValue(0);
    Check(x->value() == 2 && !editor.Dirty() && !undo->isEnabled(), "Wrong initial motion state");
    timeline->setFocus();
    QTest::keyClick(timeline, Qt::Key_Right);
    Check(frame->value() == 1, "Timeline did not advance one frame");
    QTest::keyClick(timeline, Qt::Key_Left);
    Check(frame->value() == 0, "Timeline did not step back");
    frame->setValue(3);
    const auto original = [&] { return x->value() == 10 && y->value() == 4 && z->value() == 2; };
    const auto edited = [&] { return x->value() == 7.25 && y->value() == -2.5 && z->value() == .75; };
    Check(original(), "Frame 3 did not load the last duplicate key");

    x->setValue(7.25);
    y->setValue(-2.5);
    z->setValue(.75);
    const auto evaluated = editor.EvaluationCount();
    Check(evaluated > 0 && edited() && editor.Dirty() && !play->isEnabled() &&
          !editor.SaveBones(output) && !QFile::exists(output), "Draft can be played or saved before registration");
    for (QSize size : {QSize(800, 480), QSize(1024, 600)}) {
        if (editor.size() != size) {
            const auto previous = editor.DrawCount();
            editor.resize(size);
            WaitForDraw(editor, previous);
        }
        QSet<QString> captions;
        for (int index : {0, 1, 2}) {
            language->setCurrentIndex(index);
            CheckLayout(editor, size);
            captions.insert(add->text() + play->text() + preview->text());
            Check(language->currentIndex() == index && frame->value() == 3 &&
                  bone->currentIndex() == 0 && edited() && editor.Dirty() &&
                  !undo->isEnabled(), "Language switch changed draft or history");
            Check(editor.EvaluationCount() == evaluated, "Layout or language re-evaluated the scene");
        }
        Check(captions.size() == 3, "Chinese, Japanese and English controls did not change");
    }

    Click(add);
    Check(edited() && editor.Dirty() && undo->isEnabled() && !redo->isEnabled(), "Registration failed");
    Click(undo);
    Check(original() && !editor.Dirty() && redo->isEnabled(), "Undo did not restore source pose");
    Click(redo);
    Check(edited() && editor.Dirty(), "Redo lost pose");
    Check(!editor.SaveBones(model) && !editor.SaveBones(motion) && editor.Dirty() && edited(),
          "Saving onto either source should be refused without losing edits");
    if (!editor.SaveBones(output)) throw std::runtime_error(editor.Error().toStdString());
    Check(!editor.Dirty(), "Saving did not mark the edit clean");
    CheckSaved(output);
    Check(editor.OpenMotion(motion), "Reload of original VMD failed");
    frame->setValue(3);
    Check(original(), "Original VMD changed during export");
    Check(editor.OpenMotion(output), "Editor could not reopen saved VMD");
    frame->setValue(3);
    Check(edited() && !editor.Dirty(), "Reloaded pose differs from registered key");

    for (const auto* name : {"broken.pmx", "broken.vmd"}) {
        QFile bad(dir.filePath(name));
        Check(bad.open(QIODevice::WriteOnly) && bad.write("broken") == 6, "Fixture write failed");
        bad.close();
        const bool opened = bad.fileName().endsWith(".pmx")
                          ? editor.OpenModel(bad.fileName()) : editor.OpenMotion(bad.fileName());
        Check(!opened && !editor.Error().isEmpty() && bone->count() == 2 && frame->value() == 3 &&
              edited() && !editor.Dirty(), "Malformed file replaced the current scene");
    }
    Click(preview);
    Check(!timeline->isVisible(), "Preview did not hide editing controls");
    Click(preview);
    Check(timeline->isVisible() && edited(), "Preview did not restore the editing workspace");

    frame->setValue(0);
    const auto idle = editor.EvaluationCount();
    const auto drawn = editor.DrawCount();
    const auto playLabel = play->text();
    Click(play);
    Check(QTest::qWaitFor([&] { return frame->value() > 0 && editor.EvaluationCount() > idle; }, 5000),
          "Playback did not advance");
    Click(play);
    const int paused = frame->value();
    const auto stopped = editor.EvaluationCount();
    WaitForDraw(editor, drawn);
    QTest::qWait(150);
    Check(play->text() == playLabel && frame->value() == paused &&
          editor.EvaluationCount() == stopped && !editor.Dirty(), "Pause did not stop the scene clock");

    const auto real = qEnvironmentVariable("MMS_QT_TEST_MODEL");
    if (!real.isEmpty()) {
        const auto previous = editor.DrawCount();
        const auto action = qEnvironmentVariable("MMS_QT_TEST_MOTION");
        if (!editor.OpenModel(real) || (!action.isEmpty() && !editor.OpenMotion(action)))
            throw std::runtime_error(editor.Error().toStdString());
        WaitForDraw(editor, previous);
        for (int t : {1, 3, 0}) {
            const auto before = editor.DrawCount();
            frame->setValue(t);
            WaitForDraw(editor, before);
            Check(frame->value() == t && editor.Error().isEmpty(), "Real model seek failed");
        }
        std::cout << "PASS real model replacement and seek, bones=" << bone->count() << std::endl;
    }
    if (const auto png = qEnvironmentVariable("MMS_QT_TEST_SCREENSHOT"); !png.isEmpty()) {
        language->setCurrentIndex(0);
        timeline->setFocus();
        QTest::qWait(150);
        // A native Vulkan child is not painted by QWidget::grab. Read only this
        // editor's swapchain so the test also works on composited desktops.
        auto screen = editor.grab();
        QVulkanWindow* view = nullptr;
        for (auto* window : QApplication::allWindows())
            if (editor.windowHandle()->isAncestorOf(window))
                if (auto* child = qobject_cast<QVulkanWindow*>(window)) view = child;
        Check(view && view->supportsGrab(), "The swapchain cannot be read back");
        auto scene = view->grab();
        Check(!scene.isNull(), "No viewport image");
        if (view->colorFormat() == VK_FORMAT_B8G8R8A8_UNORM || view->colorFormat() == VK_FORMAT_B8G8R8A8_SRGB)
            scene.rgbSwap();
        QPainter painter(&screen);
        painter.drawImage(QRect(editor.mapFromGlobal(view->mapToGlobal(QPoint())), view->size()), scene);
        painter.end();
        Check(screen.save(png), "Failed to save the editor window");
    }
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    mikumikustudio::desktop::ApplyMikuTheme(app);
    Check(argc == 3, "usage: qt_editor_tests core_scene_tests temporary-directory");
    const auto root = QString::fromLocal8Bit(argv[2]);
    Check(QDir().mkpath(root), "Cannot prepare fixture root");
    QTemporaryDir work(QDir(root).filePath("qt-editor-XXXXXX"));
    Check(work.isValid(), "Cannot create temporary directory");
    QProcess fixture;
    fixture.start(QString::fromLocal8Bit(argv[1]), {"--write-fixture", work.path()});
    const bool done = fixture.waitForFinished(30000);
    Check(done && fixture.exitStatus() == QProcess::NormalExit && fixture.exitCode() == 0,
          "Fixture generation failed. " + fixture.errorString() + QString::fromUtf8(fixture.readAllStandardError()));

    QVulkanInstance instance;
    instance.setApiVersion(QVersionNumber(1, 0, 0));
    Check(instance.create(), "Cannot initialize Vulkan");
    // Dismiss unexpected modal dialogs during a nested Qt event loop. The
    // editor is stack-owned so failures never request an interactive close.
    bool unexpectedDialog = false;
    QTimer guard;
    QObject::connect(&guard, &QTimer::timeout, [&] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            unexpectedDialog = true;
            dialog->reject();
        }
    });
    guard.start(50);
    Editor editor(instance, true);
    Exercise(editor, QDir(work.path()));
    std::cout << "PASS editor interactions, evaluations=" << editor.EvaluationCount()
              << " draws=" << editor.DrawCount() << std::endl;
    Check(!unexpectedDialog, "Unexpected modal dialog during editor test");
    return 0;
} catch (const std::exception& e) {
    std::cerr << "qt_editor_tests: " << e.what() << '\n';
    return 1;
}
