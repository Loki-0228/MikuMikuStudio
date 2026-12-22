#pragma once

#include <QWidget>
#include <cstdint>
#include <functional>
#include <vector>

namespace mikumikustudio::desktop {

class Timeline final : public QWidget {
public:
    explicit Timeline(QWidget* parent = nullptr);
    void SetTrack(const std::vector<std::uint32_t>& keys);
    void SetFrame(int frame);
    std::function<void(int)> onSeek;
    QSize sizeHint() const override { return {320, 68}; }

protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    friend class TimelineAccess;
    int Span() const;
    int X(int frame) const;
    int RulerHeight() const;
    int Hit(QPointF position, bool snap) const;
    void Follow();
    void Seek(int frame);
    void Announce();

    std::vector<std::uint32_t> keys_;
    int first_ = 0, frame_ = 0;
    QPointF press_;
    int candidate_ = -1;
    bool scrubbing_ = false;
};

} // namespace mikumikustudio::desktop
