#pragma once

#include <QApplication>
#include <QPalette>

namespace mikumikustudio::desktop {

inline void ApplyMikuTheme(QApplication& app) {
    app.setStyle("Fusion");
    // Share the accent and its foreground with text selection and the painted timeline.
    QPalette colors = app.palette();
    colors.setColor(QPalette::Window, QColor(0x101c20));
    colors.setColor(QPalette::WindowText, QColor(0xe7f6f4));
    colors.setColor(QPalette::Base, QColor(0x102326));
    colors.setColor(QPalette::AlternateBase, QColor(0x193438));
    colors.setColor(QPalette::Text, QColor(0xe7f6f4));
    colors.setColor(QPalette::Button, QColor(0x234247));
    colors.setColor(QPalette::ButtonText, QColor(0xe7f6f4));
    colors.setColor(QPalette::Highlight, QColor(0x39c5bb));
    colors.setColor(QPalette::HighlightedText, QColor(0x062624));
    colors.setColor(QPalette::Light, QColor(0x86cecb));
    colors.setColor(QPalette::Midlight, QColor(0x71a29f));
    colors.setColor(QPalette::Mid, QColor(0x37585b));
    colors.setColor(QPalette::Dark, QColor(0x102326));
    colors.setColor(QPalette::Shadow, QColor(0x091519));
    for (auto role : {QPalette::ButtonText, QPalette::Text, QPalette::WindowText})
        colors.setColor(QPalette::Disabled, role, QColor(0x95aeac));
    colors.setColor(QPalette::ToolTipBase, QColor(0x193438));
    colors.setColor(QPalette::ToolTipText, QColor(0xe7f6f4));
    app.setPalette(colors);
}

} // namespace mikumikustudio::desktop
