#include "timeline.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/timeline_ruler.hpp"

#include <QAccessibleWidget>
#include <QApplication>
#include <QFontInfo>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace mikumikustudio::desktop {
namespace {
constexpr int pitch = 14, margin = 12;
constexpr int maximum = frame_limits::maximum;
constexpr int fps = 30; // VMD author frames
}

#if QT_CONFIG(accessibility)
class TimelineAccess final : public QAccessibleWidget, public QAccessibleValueInterface {
    Timeline* timeline() const { return static_cast<Timeline*>(widget()); }
public:
    explicit TimelineAccess(Timeline* owner) : QAccessibleWidget(owner, QAccessible::Slider) {}
    void* interface_cast(QAccessible::InterfaceType type) override {
        if (type == QAccessible::ValueInterface) return static_cast<QAccessibleValueInterface*>(this);
        return QAccessibleWidget::interface_cast(type);
    }
    QString text(QAccessible::Text type) const override {
        if (type == QAccessible::Value) return QString::number(timeline()->frame_);
        return QAccessibleWidget::text(type);
    }
    QVariant currentValue() const override { return timeline()->frame_; }
    QVariant minimumValue() const override { return 0; }
    QVariant maximumValue() const override { return maximum; }
    QVariant minimumStepSize() const override { return 1; }
    void setCurrentValue(const QVariant& value) override {
        bool ok = false;
        const auto target = value.toInt(&ok);
        if (ok) timeline()->Seek(target);
    }
    QStringList actionNames() const override {
        return QAccessibleWidget::actionNames() << decreaseAction() << increaseAction();
    }
    void doAction(const QString& action) override {
        if (action == decreaseAction()) timeline()->Seek(timeline()->frame_ - 1);
        else if (action == increaseAction()) timeline()->Seek(timeline()->frame_ + 1);
        else QAccessibleWidget::doAction(action);
    }
};
#endif

Timeline::Timeline(QWidget* parent) : QWidget(parent) {
#if QT_CONFIG(accessibility)
    QAccessible::registerAccessibleInterface(new TimelineAccess(this));
#endif
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(130, 56);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
}

void Timeline::SetTrack(const std::vector<std::uint32_t>& keys) {
    if (keys == keys_) return;
    keys_ = keys;
    if (!std::is_sorted(keys_.begin(), keys_.end())) std::sort(keys_.begin(), keys_.end());
    keys_.erase(std::upper_bound(keys_.begin(), keys_.end(), std::uint32_t(maximum)), keys_.end());
    keys_.erase(std::unique(keys_.begin(), keys_.end()), keys_.end());
    candidate_ = -1;
    scrubbing_ = false;
    update();
}

int Timeline::Span() const { return std::max(1, (width() - 2 * margin) / pitch); }
int Timeline::X(int frame) const { return (width() - Span() * pitch) / 2 + (frame - first_) * pitch; }
int Timeline::RulerHeight() const { return std::clamp(fontMetrics().height() + 13, 26, height() - 24); }

void Timeline::Follow() {
    const int span = Span();
    first_ = std::clamp(first_, std::max(0, frame_ - span), std::min(frame_, maximum - span));
}

void Timeline::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    Follow();
}

void Timeline::SetFrame(int frame) {
    frame = std::clamp(frame, 0, maximum);
    if (frame == frame_) return;
    frame_ = frame;
    Follow();
    update();
    if (!scrubbing_) Announce();
}

void Timeline::Announce() {
#if QT_CONFIG(accessibility)
    if (isVisible() && QAccessible::isActive()) {
        QAccessibleValueChangeEvent change(this, frame_);
        QAccessible::updateAccessibility(&change);
    }
#endif
}

void Timeline::paintEvent(QPaintEvent*) {
    const auto colors = palette();
    const QColor background = colors.base().color(), accent = colors.highlight().color();
    const QColor text = colors.text().color(), muted = colors.light().color(), grid = colors.mid().color();
    QPainter p(this);
    p.fillRect(rect(), background);
    if (!isEnabled()) p.setOpacity(.65);
    const int last = first_ + Span(), ruler = RulerHeight(), row = (height() + ruler) / 2;
    const int head = X(frame_);
    p.fillRect(0, 0, width(), ruler, colors.alternateBase());
    p.setPen(grid);
    p.drawLine(0, ruler, width(), ruler);
    p.drawLine(0, row, width(), row);

    // Reserve the current frame first. At a clipped edge move the label,
    // keeping the pointer and the diamond on the exact frame coordinate.
    auto font = p.font();
    const auto metrics = p.fontMetrics();
    const auto widest = metrics.horizontalAdvance(QString::number(last));
    const qreal scale = std::min({1., (ruler - 12.) / metrics.height(), (width() - 22.) / std::max(1, widest)});
    if (scale < 1) {
        font.setPixelSize(std::max(1, int(QFontInfo(font).pixelSize() * scale)));
        p.setFont(font);
    }
    const auto fm = p.fontMetrics();
    const QString number = QString::number(frame_);
    const int badgeWidth = std::min(width() - 8, std::max(24, fm.horizontalAdvance(number) + 12));
    const QRect badge(std::clamp(head - badgeWidth / 2, 4, width() - 4 - badgeWidth),
                      3, badgeWidth, ruler - 10);
    int interval = timeline_ruler::MajorInterval(fps);
    while (interval * pitch < fm.horizontalAdvance(QString::number(last)) + 12) interval *= 2;
    for (int t = first_; t <= last; ++t) {
        const int x = X(t);
        const bool second = timeline_ruler::IsSecond(t, fps);
        const bool major = timeline_ruler::Label(t, fps);
        if (major) {
            p.setPen(grid);
            p.drawLine(x, ruler, x, height() - 1);
        }
        p.setPen(major ? muted : colors.midlight().color());
        p.drawLine(x, ruler - (second ? 7 : major ? 5 : 3), x, ruler - 1);
        if (t % interval) continue;
        const auto label = QString::number(t);
        const int w = fm.horizontalAdvance(label) + 4;
        const QRect box(x - w / 2, badge.y(), w, badge.height());
        if (!rect().contains(box) || badge.adjusted(-5, 0, 5, 0).intersects(box)) continue;
        p.setPen(second ? text : muted);
        p.drawText(box, Qt::AlignCenter, label);
    }

    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawRoundedRect(badge, 4, 4);
    p.drawPolygon(QPolygon{{head - 5, ruler - 8}, {head + 5, ruler - 8}, {head, ruler - 2}});
    p.fillRect(head - 1, ruler - 3, 2, height() - ruler, accent);
    p.setPen(colors.highlightedText().color());
    p.drawText(badge, Qt::AlignCenter, number);

    auto key = std::lower_bound(keys_.begin(), keys_.end(), std::uint32_t(first_));
    for (; key != keys_.end() && *key <= std::uint32_t(last); ++key) {
        const int t = int(*key), x = X(t);
        const bool selected = t == frame_, pressed = t == candidate_ && !scrubbing_;
        const int r = selected ? 6 : 5;
        p.setPen(QPen(selected || pressed ? accent : background, selected || pressed ? 2 : 1));
        p.setBrush(selected ? background : text);
        p.drawPolygon(QPolygon{{x, row - r}, {x + r, row}, {x, row + r}, {x - r, row}});
        if (selected) p.fillRect(x - 1, row - 1, 2, 2, accent);
    }
    if (hasFocus()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(accent, 1, Qt::DashLine));
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 4, 4);
    }
}

int Timeline::Hit(QPointF position, bool snap) const {
    const double f = first_ + (position.x() - X(first_)) / pitch;
    const int nearest = qRound(std::clamp(f, 0., double(maximum)));
    if (!snap || position.y() < RulerHeight()) return nearest;
    // A 20 logical pixel wide target spans the key lane. Adjacent targets
    // can overlap, so prefer the closest center. The ruler never snaps.
    const auto start = std::uint32_t(std::max(first_, nearest - 1));
    const auto end = std::uint32_t(std::min(first_ + Span(), nearest + 1));
    auto key = std::lower_bound(keys_.begin(), keys_.end(), start);
    int target = nearest;
    qreal distance = 10;
    for (; key != keys_.end() && *key <= end; ++key) {
        const auto dx = std::abs(position.x() - X(int(*key)));
        if (dx < distance) {
            distance = dx;
            target = int(*key);
        }
    }
    return target;
}

void Timeline::Seek(int frame) {
    frame = std::clamp(frame, 0, maximum);
    // Seeking the current frame can still pause playback. The editor owns
    // the clock and acknowledges successful seeks with SetFrame.
    if (isEnabled() && isVisible() && onSeek) onSeek(frame);
}

bool Timeline::event(QEvent* event) {
    switch (event->type()) {
    case QEvent::Resize:
    case QEvent::EnabledChange:
    case QEvent::Hide:
    case QEvent::WindowDeactivate:
    case QEvent::UngrabMouse:
    case QEvent::FocusOut:
        candidate_ = -1;
        scrubbing_ = false;
        update();
        break;
    case QEvent::FocusIn: update(); break;
    default: break;
    }
    return QWidget::event(event);
}

void Timeline::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    press_ = event->position();
    candidate_ = Hit(press_, true);
    scrubbing_ = false;
    update();
}

void Timeline::mouseMoveEvent(QMouseEvent* event) {
    if (candidate_ < 0 || !(event->buttons() & Qt::LeftButton)) return QWidget::mouseMoveEvent(event);
    const auto target = Hit(event->position(), false);
    const bool moved = target != frame_ || !scrubbing_;
    if (!scrubbing_) {
        const auto delta = event->position() - press_;
        if (std::abs(delta.x()) < QApplication::startDragDistance()) return;
        scrubbing_ = true;
        update();
    }
    press_ = event->position();
    if (moved) Seek(target);
}

void Timeline::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || candidate_ < 0) return QWidget::mouseReleaseEvent(event);
    const auto target = candidate_;
    candidate_ = -1;
    update();
    if (scrubbing_) {
        scrubbing_ = false;
        const auto finalFrame = Hit(event->position(), false);
        if (event->position().x() != press_.x() && finalFrame != frame_) Seek(finalFrame);
        else Announce();
    } else if (rect().contains(event->position().toPoint())) {
        Seek(target);
    }
}

void Timeline::keyPressEvent(QKeyEvent* event) {
    const auto key = event->key();
    const auto mods = event->modifiers() & ~Qt::KeypadModifier;
    const bool ctrl = mods == Qt::ControlModifier;
    if (mods == Qt::NoModifier) {
        if (key == Qt::Key_Left) return Seek(frame_ - 1);
        if (key == Qt::Key_Right) return Seek(frame_ + 1);
        if (key == Qt::Key_Home) return Seek(0);
        if (key == Qt::Key_End) return Seek(keys_.empty() ? 0 : int(keys_.back()));
    }
    if ((ctrl && key == Qt::Key_Left) || (!mods && (key == Qt::Key_Up || key == Qt::Key_PageUp))) {
        auto found = std::lower_bound(keys_.begin(), keys_.end(), std::uint32_t(frame_));
        if (found != keys_.begin()) Seek(int(*--found));
    } else if ((ctrl && key == Qt::Key_Right) || (!mods && (key == Qt::Key_Down || key == Qt::Key_PageDown))) {
        const auto found = std::upper_bound(keys_.begin(), keys_.end(), std::uint32_t(frame_));
        if (found != keys_.end()) Seek(int(*found));
    } else QWidget::keyPressEvent(event);
}

} // namespace mikumikustudio::desktop
